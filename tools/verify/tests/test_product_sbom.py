"""Synthetic tests for tools/verify/generate_product_sbom.py (FB-007E / BH-DEL-011B).

All product manifests, artifacts, compile commands, linker maps and packaging
attributions in this file are clearly labelled synthetic fixtures.  They exercise
tool behavior only and are never genuine product build evidence.  No test uses the
network or modifies files outside temporary directories.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from typing import Any, Dict, List, Optional

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.verify import generate_product_sbom as gps
from tools.verify import generate_sbom as gs

NOW = "2026-12-29T00:00:00Z"
ADVISORY_SOURCE = REPO_ROOT / "security" / "osv" / "CVE-2026-115493.json"


class ProductFixture:
    """Builds clearly labelled synthetic product fixtures in a temporary repo."""

    def __init__(self, repo_root: Path):
        self.repo = repo_root
        self.repo.mkdir(parents=True, exist_ok=True)
        self.build_dir_rel = ""
        self.manifest_dir_rel = ""
        self.manifest_path = repo_root / "build" / "sbom" / "product-manifest.json"
        self.sbom_path = repo_root / "build" / "sbom" / "bharat-os.spdx.json"
        self.evidence_input_path: Optional[Path] = None
        self.output_path = repo_root / "build" / "sbom" / "product.spdx.json"
        self.evidence_output_path = repo_root / "build" / "sbom" / "product-evidence.json"
        self.target_path = ""
        self.pack_path = ""
        self.target_name = ""
        self.commit = "a" * 40
        self.pack_result_sha = hashlib.sha256(b"synthetic-pack-result").hexdigest()
        self.plan_sha = hashlib.sha256(b"synthetic-plan").hexdigest()

    # ------------------------------------------------------------------
    # Low-level writers
    # ------------------------------------------------------------------

    def write_bytes(self, rel: str, data: bytes) -> Path:
        path = self.repo / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def write_text(self, rel: str, text: str) -> Path:
        return self.write_bytes(rel, text.encode("utf-8"))

    def write_json(self, rel: str, value: Any) -> Path:
        return self.write_text(rel, json.dumps(value, indent=2, sort_keys=True) + "\n")

    def sha256(self, rel: str) -> str:
        return hashlib.sha256((self.repo / rel).read_bytes()).hexdigest()

    # ------------------------------------------------------------------
    # Common repository metadata: repository SBOM, target/pack, advisory
    # ------------------------------------------------------------------

    def write_common_metadata(self) -> None:
        (self.repo / "third_party").mkdir(parents=True, exist_ok=True)

        # Stub source files (for lexical attribution only; not compiled).
        for rel in (
            "core/kernel/src/main.c",
            "core/boot/init_module.c",
            "apps/gui/main.c",
            "third_party/lvgl/upstream/src/lv_init.c",
            "third_party/lvgl/upstream/src/lv_obj.c",
            "third_party/tf-psa-crypto/upstream/library/hash.c",
            "third_party/tf-psa-crypto/upstream/library/aes.c",
        ):
            self.write_text(rel, f"/* synthetic fixture source stub: {rel} */\n")

        # Synthetic target and pack metadata files.
        self.write_text(
            "delivery/targets/qemu/x86_64_desktop_gui.yaml",
            "name: x86_64_desktop_gui_synthetic\n"
            "arch: x86_64\n"
            "board: qemu-virt-x86_64\n"
            "synthetic_fixture: true\n"
            "build:\n"
            "  cmake_defs:\n"
            "    BHARAT_UI_LVGL: \"ON\"\n"
            "    BHARAT_TF_PSA_CRYPTO: \"ON\"\n",
        )
        self.write_text(
            "delivery/targets/qemu/arm32_rtos_mpu_headless.yaml",
            "name: arm32_rtos_mpu_headless_synthetic\n"
            "arch: arm32\n"
            "board: qemu-virt-arm32\n"
            "synthetic_fixture: true\n"
            "build:\n"
            "  cmake_defs:\n"
            "    BHARAT_UI_LVGL: \"OFF\"\n"
            "    BHARAT_TF_PSA_CRYPTO: \"OFF\"\n",
        )
        self.write_text(
            "delivery/packs/industrial/monitor.yaml",
            "schema_version: 1\n"
            "name: industrial/monitor\n"
            "synthetic_fixture: true\n",
        )
        self.write_text(
            "delivery/packs/automotive/gateway.yaml",
            "schema_version: 1\n"
            "name: automotive/gateway\n"
            "synthetic_fixture: true\n",
        )

        # Repository-level SPDX 2.3 SBOM (synthetic, but compliant with SPDX schema).
        root_id = "SPDXRef-Package-bharat-os-root"
        lvgl_id = "SPDXRef-Package-third-party-lvgl"
        tf_id = "SPDXRef-Package-third-party-tf-psa-crypto"

        def component_package(
            spdx_id: str,
            name: str,
            version: str,
            path: str,
            repo_url: str,
            revision: str,
            archive_sha: str,
            license_declared: str,
        ) -> Dict[str, Any]:
            return {
                "SPDXID": spdx_id,
                "name": name,
                "versionInfo": version,
                "downloadLocation": repo_url,
                "filesAnalyzed": False,
                "primaryPackagePurpose": "SOURCE",
                "licenseDeclared": license_declared,
                "licenseConcluded": "NOASSERTION",
                "copyrightText": "NOASSERTION",
                "checksums": [{"algorithm": "SHA256", "checksumValue": archive_sha}],
                "comment": "\n".join(
                    [
                        f"Repository-relative source location: {path}",
                        f"Version: {version} (source: synthetic fixture)",
                        f"Declared license: {license_declared} (source: synthetic fixture, origin: local)",
                        "Local patches: none declared (source: synthetic fixture)",
                        "Source tree verification: MATCH (vendored root: synthetic fixture; identical: 1; modified: 0; added: 0; missing: 0; excluded: 0)",
                        "Source archive SHA-256: declared value 'placeholder' is a placeholder, not a checksum",
                        "Source archive verification state: NOT_PERFORMED",
                    ]
                ),
                "sourceInfo": (
                    f"Upstream repository: {repo_url}; Upstream revision: {revision}; "
                    "Local patches: none declared (source: synthetic fixture)"
                ),
                "externalRefs": [
                    {
                        "referenceCategory": "PACKAGE-MANAGER",
                        "referenceType": "purl",
                        "referenceLocator": f"pkg:github/{name.lower().replace('_', '-')}@{version}",
                    }
                ],
            }

        packages = [
            {
                "SPDXID": root_id,
                "name": "Bharat-OS",
                "downloadLocation": "https://github.com/CloudCarpentry/Bharat-OS.git",
                "filesAnalyzed": False,
                "primaryPackagePurpose": "OPERATING_SYSTEM",
                "licenseDeclared": "NOASSERTION",
                "licenseConcluded": "NOASSERTION",
                "copyrightText": "NOASSERTION",
                "sourceInfo": "Synthetic fixture repository source snapshot; not a real product build.",
                "comment": "Synthetic repository-level source dependency SBOM for FB-007E tests.",
            },
            component_package(
                lvgl_id,
                "LVGL",
                "9.5.0",
                "third_party/lvgl",
                "https://github.com/lvgl/lvgl",
                "a" * 40,
                "1" * 64,
                "MIT",
            ),
            component_package(
                tf_id,
                "TF-PSA-Crypto",
                "1.2.0",
                "third_party/tf-psa-crypto",
                "https://github.com/mbed-tls/tf-psa-crypto",
                "b" * 40,
                "2" * 64,
                "Apache-2.0",
            ),
        ]
        document = {
            "spdxVersion": "SPDX-2.3",
            "dataLicense": "CC0-1.0",
            "SPDXID": "SPDXRef-DOCUMENT",
            "name": "synthetic-repository-sbom",
            "documentNamespace": "https://example.invalid/synthetic/bharat-os-repository-sbom",
            "documentDescribes": [root_id],
            "creationInfo": {
                "created": NOW,
                "creators": ["Tool: synthetic-fb-007e-fixture"],
            },
            "packages": packages,
            "files": [],
            "relationships": [
                {"spdxElementId": "SPDXRef-DOCUMENT", "relationshipType": "DESCRIBES", "relatedSpdxElement": root_id},
                {"spdxElementId": root_id, "relationshipType": "CONTAINS", "relatedSpdxElement": lvgl_id},
                {"spdxElementId": root_id, "relationshipType": "CONTAINS", "relatedSpdxElement": tf_id},
            ],
        }
        self.write_json("build/sbom/bharat-os.spdx.json", document)

        if ADVISORY_SOURCE.is_file():
            (self.repo / "security" / "osv").mkdir(parents=True, exist_ok=True)
            (self.repo / "security" / "osv" / ADVISORY_SOURCE.name).write_bytes(
                ADVISORY_SOURCE.read_bytes()
            )

    # ------------------------------------------------------------------
    # Fixture creation
    # ------------------------------------------------------------------

    def create(
        self,
        profile: str = "gui",
        *,
        lvgl_mode: Optional[str] = None,
        tf_psa_mode: Optional[str] = None,
        linker_maps: bool = True,
        build_manifest: bool = True,
        run_manifest: bool = True,
        pack_report: bool = True,
        compile_commands: bool = True,
        selection: Optional[List[Dict[str, Any]]] = None,
        packaged_lvgl: bool = False,
        extra_evidence: Optional[Dict[str, Any]] = None,
        dirty_tree: bool = False,
        commit: Optional[str] = None,
        git_init: bool = False,
        synthetic_fixture: bool = True,
    ) -> "ProductFixture":
        self.write_common_metadata()
        self.commit = commit if commit is not None else self.commit
        if git_init:
            subprocess.run(["git", "init", "-q"], cwd=self.repo, check=True, capture_output=True, text=True)
            subprocess.run(
                [
                    "git",
                    "-c",
                    "user.name=Synthetic Fixture",
                    "-c",
                    "user.email=synthetic@example.invalid",
                    "commit",
                    "--allow-empty",
                    "-q",
                    "-m",
                    "synthetic fixture init",
                ],
                cwd=self.repo,
                check=True,
                capture_output=True,
                text=True,
            )

        if profile == "gui":
            self.build_dir_rel = "build/x86_64-gui"
            self.manifest_dir_rel = "build/x86_64-gui/manifests"
            self.target_path = "delivery/targets/qemu/x86_64_desktop_gui.yaml"
            self.pack_path = "delivery/packs/industrial/monitor.yaml"
            self.target_name = "x86_64_desktop_gui_synthetic"
            product = {
                "name": "desktop-gui-synthetic",
                "pack": "industrial/monitor",
                "board": "qemu-virt-x86_64",
                "architecture": "x86_64",
                "memory_model": "MMU_FULL",
                "execution_profile": "desktop",
                "personality": "native",
                "runtime_model": "dynamic",
                "target_yaml": self.target_path,
                "target_name": self.target_name,
                "build_mode": "release",
            }
            lvgl_mode = lvgl_mode or "linked"
            tf_psa_mode = tf_psa_mode or "linked"
            binaries = {
                "kernel_elf": f"{self.build_dir_rel}/kernel/kernel.elf",
                "application_elf": f"{self.build_dir_rel}/kernel/bharat_ui_gui.elf",
                "init_module": f"{self.build_dir_rel}/packaged/init_module.bin",
            }
            map_files = {
                f"{self.build_dir_rel}/kernel/kernel.map": (
                    "kernel",
                    binaries["kernel_elf"],
                    ["CMakeFiles/kernel.dir/core/kernel/src/main.c.o"]
                    + (
                        ["libtf_psa_crypto.a(hash.c.o)", "libtf_psa_crypto.a(aes.c.o)"]
                        if tf_psa_mode == "linked"
                        else []
                    ),
                ),
                f"{self.build_dir_rel}/kernel/bharat_ui_gui.map": (
                    "bharat_ui_gui",
                    binaries["application_elf"],
                    ["CMakeFiles/bharat_ui_gui.dir/apps/gui/main.c.o"]
                    + (
                        ["libgui_lvgl.a(lv_init.c.o)", "libgui_lvgl.a(lv_obj.c.o)"]
                        if lvgl_mode == "linked"
                        else []
                    ),
                ),
                f"{self.build_dir_rel}/packaged/init_module.map": (
                    "init_module",
                    binaries["init_module"],
                    ["CMakeFiles/init_module.dir/core/boot/init_module.c.o"],
                ),
            }
            compile_entries = [
                {
                    "directory": ".",
                    "file": "core/kernel/src/main.c",
                    "output": f"{self.build_dir_rel}/CMakeFiles/kernel.dir/core/kernel/src/main.c.o",
                },
                {
                    "directory": ".",
                    "file": "apps/gui/main.c",
                    "output": f"{self.build_dir_rel}/CMakeFiles/bharat_ui_gui.dir/apps/gui/main.c.o",
                },
                {
                    "directory": ".",
                    "file": "core/boot/init_module.c",
                    "output": f"{self.build_dir_rel}/CMakeFiles/init_module.dir/core/boot/init_module.c.o",
                },
            ]
            cache_switches = {"BHARAT_UI_LVGL": "ON", "BHARAT_TF_PSA_CRYPTO": "ON"}
            config_defines = {"BHARAT_UI_LVGL": "1", "BHARAT_TF_PSA_CRYPTO": "1"}
        elif profile == "arm32":
            self.build_dir_rel = "build/arm32-headless"
            self.manifest_dir_rel = "build/arm32-headless/manifests"
            self.target_path = "delivery/targets/qemu/arm32_rtos_mpu_headless.yaml"
            self.pack_path = "delivery/packs/automotive/gateway.yaml"
            self.target_name = "arm32_rtos_mpu_headless_synthetic"
            product = {
                "name": "arm32-mpu-headless-synthetic",
                "pack": "automotive/gateway",
                "board": "qemu-virt-arm32",
                "architecture": "arm32",
                "memory_model": "MPU_ONLY",
                "execution_profile": "rt",
                "personality": "native",
                "runtime_model": "static",
                "target_yaml": self.target_path,
                "target_name": self.target_name,
                "build_mode": "release",
            }
            lvgl_mode = lvgl_mode or "excluded"
            tf_psa_mode = tf_psa_mode or "excluded"
            binaries = {
                "kernel_elf": f"{self.build_dir_rel}/kernel/kernel.elf",
                "init_module": f"{self.build_dir_rel}/packaged/init_module.bin",
            }
            map_files = {
                f"{self.build_dir_rel}/kernel/kernel.map": (
                    "kernel",
                    binaries["kernel_elf"],
                    ["CMakeFiles/kernel.dir/core/kernel/src/main.c.o"],
                ),
                f"{self.build_dir_rel}/packaged/init_module.map": (
                    "init_module",
                    binaries["init_module"],
                    ["CMakeFiles/init_module.dir/core/boot/init_module.c.o"],
                ),
            }
            compile_entries = [
                {
                    "directory": ".",
                    "file": "core/kernel/src/main.c",
                    "output": f"{self.build_dir_rel}/CMakeFiles/kernel.dir/core/kernel/src/main.c.o",
                },
                {
                    "directory": ".",
                    "file": "core/boot/init_module.c",
                    "output": f"{self.build_dir_rel}/CMakeFiles/init_module.dir/core/boot/init_module.c.o",
                },
            ]
            cache_switches = {"BHARAT_UI_LVGL": "OFF", "BHARAT_TF_PSA_CRYPTO": "OFF"}
            config_defines = {"BHARAT_UI_LVGL": "0", "BHARAT_TF_PSA_CRYPTO": "0"}
        else:
            raise ValueError(f"unknown synthetic profile: {profile}")

        # Add third-party compile commands according to requested evidence modes.
        if lvgl_mode in ("linked", "compiled_archive"):
            compile_entries.extend(
                [
                    {
                        "directory": ".",
                        "file": "third_party/lvgl/upstream/src/lv_init.c",
                        "output": f"{self.build_dir_rel}/CMakeFiles/gui_lvgl.dir/third_party/lvgl/upstream/src/lv_init.c.o",
                    },
                    {
                        "directory": ".",
                        "file": "third_party/lvgl/upstream/src/lv_obj.c",
                        "output": f"{self.build_dir_rel}/CMakeFiles/gui_lvgl.dir/third_party/lvgl/upstream/src/lv_obj.c.o",
                    },
                ]
            )
        if tf_psa_mode in ("linked", "compiled_archive"):
            compile_entries.extend(
                [
                    {
                        "directory": ".",
                        "file": "third_party/tf-psa-crypto/upstream/library/hash.c",
                        "output": f"{self.build_dir_rel}/CMakeFiles/tf_psa_crypto.dir/third_party/tf-psa-crypto/upstream/library/hash.c.o",
                    },
                    {
                        "directory": ".",
                        "file": "third_party/tf-psa-crypto/upstream/library/aes.c",
                        "output": f"{self.build_dir_rel}/CMakeFiles/tf_psa_crypto.dir/third_party/tf-psa-crypto/upstream/library/aes.c.o",
                    },
                ]
            )

        # Configuration files.
        cache_lines = [f"{key}:BOOL={value}" for key, value in sorted(cache_switches.items())]
        cache_lines.extend(
            [
                "CMAKE_BUILD_TYPE:STRING=Release",
                "SyntheticFixture:BOOL=ON",
            ]
        )
        self.write_text(
            f"{self.build_dir_rel}/CMakeCache.txt", "\n".join(cache_lines) + "\n"
        )
        self.write_text(
            f"{self.build_dir_rel}/generated/include/bharat_config.h",
            "#ifndef BHARAT_CONFIG_H\n#define BHARAT_CONFIG_H\n"
            + "\n".join(f"#define {key} {value}" for key, value in sorted(config_defines.items()))
            + "\n#endif\n",
        )

        # Product binary artifacts (clearly labelled synthetic bytes).
        for kind, rel in binaries.items():
            self.write_bytes(
                rel,
                (
                    "SYNTHETIC FIXTURE - NOT A REAL PRODUCT ARTIFACT\n"
                    f"profile={profile}\nkind={kind}\npath={rel}\n"
                ).encode("utf-8"),
            )

        # Optional compiled static archive (not linked into final image unless map says so).
        static_archive_path: Optional[str] = None
        if lvgl_mode == "compiled_archive":
            static_archive_path = f"{self.build_dir_rel}/lib/libgui_lvgl.a"
            self.write_bytes(
                static_archive_path,
                b"!<arch>\nSYNTHETIC FIXTURE STATIC ARCHIVE - NOT A REAL BUILD OUTPUT\n",
            )

        if compile_commands:
            self.write_json(f"{self.build_dir_rel}/compile_commands.json", compile_entries)

        # Linker maps.
        if linker_maps:
            for map_rel, (_target, _artifact, tokens) in sorted(map_files.items()):
                lines = [
                    "SYNTHETIC FIXTURE LINKER MAP - NOT A REAL PRODUCT BUILD OUTPUT",
                    f"Artifact: {_artifact}",
                ]
                for token in tokens:
                    lines.append(f"{token}:")
                    lines.append("    0x00000000 0x00000010 0x00000010 0x00000004 synthetic_symbol")
                self.write_text(map_rel, "\n".join(lines) + "\n")

        # Standard build/package evidence files.
        build_manifest_artifacts: List[Dict[str, Any]] = []
        for kind, rel in sorted(binaries.items()):
            build_manifest_artifacts.append({"kind": kind, "path": rel})
        if static_archive_path:
            build_manifest_artifacts.append({"kind": "static_archive", "path": static_archive_path})
        if build_manifest:
            self.write_json(
                f"{self.manifest_dir_rel}/build-manifest.json",
                {
                    "synthetic_fixture": True,
                    "target_name": self.target_name,
                    "build_dir": self.build_dir_rel,
                    "artifacts": build_manifest_artifacts,
                },
            )
        if run_manifest:
            self.write_json(
                f"{self.manifest_dir_rel}/run-manifest.json",
                {
                    "synthetic_fixture": True,
                    "target_name": self.target_name,
                    "arch": product["architecture"],
                    "board": product["board"],
                    "artifacts": {
                        "canonical_elf": binaries["kernel_elf"],
                        "boot_artifact": binaries["kernel_elf"],
                        "init_module": binaries["init_module"],
                    },
                },
            )
        if pack_report:
            self.write_json(
                f"{self.manifest_dir_rel}/pack-report.json",
                {
                    "synthetic_fixture": True,
                    "target": self.target_name,
                    "pack": product["pack"],
                    "product": product["name"],
                    "machine": {
                        "arch": product["architecture"],
                        "board": product["board"],
                        "memory_model": product["memory_model"],
                    },
                    "pack_result_sha256": self.pack_result_sha,
                    "inventory": {"boot_modules": ["init_module"]},
                    "parts_absent": [],
                    "problems": [],
                    "simulation_status": "NOT_RUN",
                },
            )
        self.write_json(
            f"{self.manifest_dir_rel}/footprint-report.json",
            {
                "synthetic_fixture": True,
                "target": self.target_name,
                "arch": product["architecture"],
                "status": "VERIFIED",
            },
        )

        # Supplemental evidence input (selection/packaging/extra attributes).
        supplemental: Dict[str, Any] = {}
        if synthetic_fixture:
            supplemental["synthetic_fixture"] = True
            supplemental["note"] = (
                "Clearly labelled synthetic fixture for FB-007E tests; not genuine product build evidence."
            )
        if selection is not None:
            supplemental["component_selection"] = selection
        if packaged_lvgl:
            supplemental["packaged_files"] = [
                {
                    "artifact": binaries["init_module"],
                    "component": "third_party/lvgl",
                    "files": ["share/lvgl/lvgl_bundle.bin"],
                    "evidence": "Synthetic fixture packaging attribution; not a real package.",
                }
            ]
        if extra_evidence:
            supplemental.update(extra_evidence)
        if supplemental:
            self.evidence_input_path = self.repo / self.manifest_dir_rel / "supplemental-evidence.json"
            self.write_json(
                f"{self.manifest_dir_rel}/supplemental-evidence.json", supplemental
            )

        # Product manifest artifact list: every declared artifact exists and hashes are real.
        artifact_records: List[Dict[str, Any]] = []
        declared: List[tuple[str, str]] = [(kind, rel) for kind, rel in binaries.items()]
        if static_archive_path:
            declared.append(("static_archive", static_archive_path))
        if linker_maps:
            for map_rel in sorted(map_files):
                declared.append(("kernel_map" if "kernel.map" in map_rel else "artifact_map", map_rel))
        if build_manifest:
            declared.append(("build_manifest", f"{self.manifest_dir_rel}/build-manifest.json"))
        if run_manifest:
            declared.append(("run_manifest", f"{self.manifest_dir_rel}/run-manifest.json"))
        if pack_report:
            declared.append(("pack_report", f"{self.manifest_dir_rel}/pack-report.json"))
        declared.append(("footprint_report", f"{self.manifest_dir_rel}/footprint-report.json"))
        for kind, rel in sorted(declared, key=lambda item: (item[0], item[1])):
            artifact_records.append(
                {
                    "kind": kind,
                    "path": rel,
                    "size_bytes": (self.repo / rel).stat().st_size,
                    "sha256": self.sha256(rel),
                }
            )

        config_sha = gps._compute_configuration_sha256(self.repo / self.build_dir_rel)
        assert config_sha is not None
        manifest: Dict[str, Any] = {
            "schema_version": 1,
            "synthetic_fixture": synthetic_fixture,
            "synthetic_fixture_note": (
                "Clearly labelled synthetic product fixture; NOT genuine build output or product inclusion evidence."
            ),
            "product": product,
            "provenance": {
                "commit": self.commit,
                "dirty_tree": dirty_tree,
                "target_sha256": self.sha256(self.target_path),
                "pack_sha256": self.sha256(self.pack_path),
                "configuration_sha256": config_sha,
                "pack_result_sha256": self.pack_result_sha,
                "plan_sha256": self.plan_sha,
                "toolchains": {
                    "python": "synthetic",
                    "cmake": None,
                    "ninja": None,
                    "clang": None,
                    "lld": None,
                },
            },
            "artifacts": artifact_records,
            "included_components": [
                {"id": "kernel_core", "section": "kernel_facilities", "maturity": "REAL"},
                {"id": "init_module", "section": "services", "maturity": "REAL"},
            ],
            "excluded_components": [],
            "resource_budgets": {"allowed": {}, "measured": {}, "footprint": {"status": "SYNTHETIC"}},
            "qualification": {
                "compatibility": "PASS",
                "build": "SYNTHETIC",
                "package": "SYNTHETIC",
                "footprint": "SYNTHETIC",
                "emulator": "NOT_RUN",
                "hardware": "NOT_TESTED",
            },
            "execution": {
                "timestamp_utc": NOW,
                "host_os": "linux",
                "build_dir": self.build_dir_rel,
                "synthetic_fixture": synthetic_fixture,
            },
        }
        manifest["product_identity_sha256"] = gps._product_identity_sha256(manifest)
        self.manifest_path = self.write_json(
            f"{self.manifest_dir_rel}/product-manifest.json", manifest
        )
        return self

    # ------------------------------------------------------------------
    # Helpers for tests
    # ------------------------------------------------------------------

    def run(
        self,
        *,
        strict: bool = False,
        extra_args: Optional[List[str]] = None,
        output: Optional[Path] = None,
        evidence_output: Optional[Path] = None,
        evidence_input: Optional[Path] = None,
        now: str = NOW,
    ) -> tuple[int, str, Dict[str, Any], Dict[str, Any], Optional[str]]:
        out = output or self.output_path
        ev_out = evidence_output or self.evidence_output_path
        args = [
            "--repo-root",
            str(self.repo),
            "--manifest",
            str(self.manifest_path.relative_to(self.repo)),
            "--repository-sbom",
            str(self.sbom_path.relative_to(self.repo)),
            "--output",
            str(out.relative_to(self.repo)) if out.is_relative_to(self.repo) else str(out),
            "--evidence-output",
            str(ev_out.relative_to(self.repo)) if ev_out.is_relative_to(self.repo) else str(ev_out),
            "--now",
            now,
            "--quiet",
        ]
        if evidence_input is not None:
            args.extend(["--evidence-file", str(evidence_input.relative_to(self.repo))])
        elif self.evidence_input_path is not None:
            args.extend(["--evidence-file", str(self.evidence_input_path.relative_to(self.repo))])
        if strict:
            args.append("--strict")
        args.extend(extra_args or [])
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            rc = gps.main(args)
        spdx = json.loads(out.read_text(encoding="utf-8")) if out.is_file() else {}
        evidence = json.loads(ev_out.read_text(encoding="utf-8")) if ev_out.is_file() else {}
        spdx_text = out.read_text(encoding="utf-8") if out.is_file() else None
        return rc, stderr.getvalue(), spdx, evidence, spdx_text

    def load_manifest(self) -> Dict[str, Any]:
        return json.loads(self.manifest_path.read_text(encoding="utf-8"))

    def save_manifest(self, manifest: Dict[str, Any], *, recompute_identity: bool = True) -> None:
        if recompute_identity:
            manifest["product_identity_sha256"] = gps._product_identity_sha256(manifest)
        self.manifest_path.write_text(
            json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )


class ProductSbomTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = Path(self._tmp.name)
        self.repo = self.tmp_root / "repo"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def fixture(self, profile: str = "gui", **kwargs: Any) -> ProductFixture:
        return ProductFixture(self.repo).create(profile, **kwargs)

    def classification(self, evidence: Dict[str, Any], component: str) -> Dict[str, Any]:
        for item in evidence["component_classifications"]:
            if item["component"] == component:
                return item
        self.fail(f"component {component!r} not found in evidence classifications")

    def packages_by_name(self, spdx: Dict[str, Any]) -> Dict[str, Dict[str, Any]]:
        return {p.get("name"): p for p in spdx.get("packages", [])}

    # 1. GUI product containing LVGL.
    def test_01_gui_product_containing_lvgl(self) -> None:
        f = self.fixture("gui")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0, msg=json.dumps(evidence.get("verification", {}).get("conflicts", [])))
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.LINKED)
        self.assertEqual(lvgl["confidence"], "HIGH")
        self.assertIn(f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf", lvgl["linked_artifacts"])
        self.assertNotIn(f"{f.build_dir_rel}/kernel/kernel.elf", lvgl["linked_artifacts"])
        self.assertEqual(evidence["summary"]["inventory_status"], gps.EXACT_VERIFIED)
        self.assertTrue(evidence["summary"]["exact_verified"])
        self.assertTrue(evidence["synthetic_fixture"])
        self.assertIn("LVGL", self.packages_by_name(spdx))
        gui_artifact = next(
            p for p in spdx["packages"] if p.get("packageFileName") == f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf"
        )
        lvgl_pkg = self.packages_by_name(spdx)["LVGL"]
        self.assertTrue(
            any(
                r["spdxElementId"] == gui_artifact["SPDXID"]
                and r["relationshipType"] == "CONTAINS"
                and r["relatedSpdxElement"] == lvgl_pkg["SPDXID"]
                for r in spdx["relationships"]
            )
        )

    # 2. Headless ARM32 product with verified LVGL exclusion.
    def test_02_headless_product_verified_lvgl_exclusion(self) -> None:
        f = self.fixture("arm32")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0, msg=json.dumps(evidence.get("verification", {}).get("conflicts", [])))
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.VERIFIED_EXCLUDED)
        self.assertEqual(lvgl["confidence"], "HIGH")
        self.assertFalse(lvgl["included_in_product_spdx"])
        self.assertEqual(evidence["summary"]["inventory_status"], gps.EXACT_VERIFIED)
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        self.assertEqual(spdx["spdxVersion"], "SPDX-2.3")
        self.assertEqual(evidence["product"]["architecture"], "arm32")
        self.assertEqual(evidence["product"]["memory_model"], "MPU_ONLY")

    # 3. Product containing TF-PSA-Crypto.
    def test_03_product_containing_tf_psa_crypto(self) -> None:
        f = self.fixture("gui")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        tf = self.classification(evidence, "third_party/tf-psa-crypto")
        self.assertEqual(tf["classification"], gps.LINKED)
        self.assertEqual(tf["confidence"], "HIGH")
        self.assertIn(f"{f.build_dir_rel}/kernel/kernel.elf", tf["linked_artifacts"])
        self.assertIn("TF-PSA-Crypto", self.packages_by_name(spdx))
        artifact = next(
            item for item in evidence["artifact_component_map"]
            if item["artifact"] == f"{f.build_dir_rel}/kernel/kernel.elf"
        )
        components = {c["component"] for c in artifact["components"]}
        self.assertIn("third_party/tf-psa-crypto", components)
        tf_artifact = next(
            p for p in spdx["packages"] if p.get("packageFileName") == f"{f.build_dir_rel}/kernel/kernel.elf"
        )
        tf_pkg = self.packages_by_name(spdx)["TF-PSA-Crypto"]
        self.assertTrue(
            any(
                r["spdxElementId"] == tf_artifact["SPDXID"]
                and r["relatedSpdxElement"] == tf_pkg["SPDXID"]
                and r["relationshipType"] == "CONTAINS"
                for r in spdx["relationships"]
            )
        )

    # 4. Planned but not compiled dependency.
    def test_04_planned_but_not_compiled_dependency(self) -> None:
        f = self.fixture(
            "arm32",
            lvgl_mode="excluded",
            selection=[
                {
                    "component": "third_party/lvgl",
                    "status": "SELECTED",
                    "switch": "BHARAT_UI_LVGL",
                    "value": "ON",
                    "evidence": "Synthetic product plan selects LVGL but no compile or link evidence exists.",
                }
            ],
        )
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.SELECTED_IN_PRODUCT_PLAN)
        self.assertEqual(lvgl["confidence"], "PLAN_ONLY")
        self.assertFalse(lvgl["included_in_product_spdx"])
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PLANNED_ONLY)
        self.assertTrue(evidence["summary"]["planned_only"])
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        uncertain = evidence["vulnerability_assessment"]["buckets"]["uncertain_inclusion"]
        self.assertTrue(any(item["component"] == "third_party/lvgl" for item in uncertain))

    # 5. Compiled static archive not linked into the final artifact.
    def test_05_compiled_archive_not_linked(self) -> None:
        f = self.fixture("gui", lvgl_mode="compiled_archive")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.COMPILED)
        self.assertFalse(lvgl["verified_present"])
        self.assertFalse(lvgl["included_in_product_spdx"])
        self.assertEqual(lvgl["linked_artifacts"], [])
        self.assertIn(f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf", [
            p.get("packageFileName") for p in spdx["packages"]
        ])
        # The final GUI artifact's map does not credit LVGL, and the product SPDX
        # must not claim LVGL as a component of the image.
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        self.assertIn("third_party/lvgl", evidence["summary"]["compiled_not_linked_components"])
        gui_artifact = next(
            item for item in evidence["artifact_component_map"]
            if item["artifact"] == f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf"
        )
        self.assertNotIn("third_party/lvgl", {c["component"] for c in gui_artifact["components"]})

    # 6. Dependency linked into multiple artifacts.
    def test_06_dependency_linked_into_multiple_artifacts(self) -> None:
        f = self.fixture("gui")
        # Extend the init_module map and compile commands so LVGL is linked into
        # both the GUI application and the packaged init_module artifact.
        map_path = f.repo / f.build_dir_rel / "packaged" / "init_module.map"
        map_path.write_text(
            map_path.read_text(encoding="utf-8") + "libgui_lvgl.a(lv_init.c.o):\n    0x0 0x10\n",
            encoding="utf-8",
        )
        manifest = f.load_manifest()
        for record in manifest["artifacts"]:
            if record["path"] == f"{f.build_dir_rel}/packaged/init_module.map":
                record["sha256"] = f.sha256(record["path"])
                record["size_bytes"] = map_path.stat().st_size
        # maps are discovered from manifest artifacts; hash update is enough, but
        # product manifest identity does not include artifacts. Re-save anyway.
        f.save_manifest(manifest, recompute_identity=False)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.LINKED)
        expected = {
            f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf",
            f"{f.build_dir_rel}/packaged/init_module.bin",
        }
        self.assertTrue(expected.issubset(set(lvgl["linked_artifacts"])))
        lvgl_pkg = self.packages_by_name(spdx)["LVGL"]
        containing_artifacts = {
            r["spdxElementId"]
            for r in spdx["relationships"]
            if r["relationshipType"] == "CONTAINS" and r["relatedSpdxElement"] == lvgl_pkg["SPDXID"]
        }
        gui_artifact = next(
            p for p in spdx["packages"] if p.get("packageFileName") == f"{f.build_dir_rel}/kernel/bharat_ui_gui.elf"
        )
        init_artifact = next(
            p for p in spdx["packages"] if p.get("packageFileName") == f"{f.build_dir_rel}/packaged/init_module.bin"
        )
        self.assertIn(gui_artifact["SPDXID"], containing_artifacts)
        self.assertIn(init_artifact["SPDXID"], containing_artifacts)

    # 7. Missing linker-map evidence.
    def test_07_missing_linker_map_evidence(self) -> None:
        f = self.fixture("gui", linker_maps=False)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        codes = {item["code"] for item in evidence["verification"]["missing_evidence"]}
        self.assertIn("LINKER_MAP_MISSING", codes)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.COMPILED)
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PARTIAL)
        self.assertFalse(evidence["summary"]["exact_verified"])

    # 8. Missing build manifest.
    def test_08_missing_build_manifest(self) -> None:
        f = self.fixture("gui", build_manifest=False)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        codes = {item["code"] for item in evidence["verification"]["missing_evidence"]}
        self.assertIn("BUILD_MANIFEST_MISSING", codes)
        lvgl = self.classification(evidence, "third_party/lvgl")
        # Linker map + verified artifact still support LINKED, but evidence is partial.
        self.assertEqual(lvgl["classification"], gps.LINKED)
        self.assertEqual(lvgl["confidence"], "MEDIUM")
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PARTIAL)
        self.assertFalse(evidence["summary"]["exact_verified"])
        self.assertIn("LVGL", self.packages_by_name(spdx))

    # 9. Artifact checksum mismatch.
    def test_09_artifact_checksum_mismatch(self) -> None:
        f = self.fixture("gui")
        artifact_rel = f"{f.build_dir_rel}/kernel/kernel.elf"
        (f.repo / artifact_rel).write_bytes(b"TAMPERED SYNTHETIC ARTIFACT")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        codes = {item["code"] for item in evidence["verification"]["conflicts"]}
        self.assertIn("ARTIFACT_CHECKSUM_MISMATCH", codes)
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)
        tf = self.classification(evidence, "third_party/tf-psa-crypto")
        self.assertEqual(tf["classification"], gps.CONFLICTING_EVIDENCE)
        self.assertNotIn("TF-PSA-Crypto", self.packages_by_name(spdx))
        kernel_pkg = next(
            p for p in spdx["packages"] if p.get("packageFileName") == artifact_rel
        )
        self.assertEqual(
            kernel_pkg["checksums"][0]["checksumValue"],
            hashlib.sha256(b"TAMPERED SYNTHETIC ARTIFACT").hexdigest(),
        )

    # 10. Source revision mismatch.
    def test_10_source_revision_mismatch(self) -> None:
        f = self.fixture("gui", git_init=True, commit="b" * 40)
        rc, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        codes = {item["code"] for item in evidence["verification"]["conflicts"]}
        self.assertIn("SOURCE_REVISION_MISMATCH", codes)
        self.assertEqual(evidence["product"]["source_revision"]["revision_state"], "MISMATCH")
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.CONFLICTING_EVIDENCE)

    # 11. Conflicting build configuration.
    def test_11_conflicting_build_configuration(self) -> None:
        f = self.fixture("gui")
        cache = f.repo / f.build_dir_rel / "CMakeCache.txt"
        cache.write_text(cache.read_text(encoding="utf-8") + "BHARAT_UI_LVGL:BOOL=OFF\n", encoding="utf-8")
        rc, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        codes = {item["code"] for item in evidence["verification"]["conflicts"]}
        self.assertIn("BUILD_CONFIGURATION_MISMATCH", codes)
        self.assertEqual(evidence["product"]["build_configuration_verification"]["state"], "MISMATCH")
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.CONFLICTING_EVIDENCE)
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)

    # 12. Dirty-tree handling.
    def test_12_dirty_tree_handling(self) -> None:
        f = self.fixture("gui", dirty_tree=True)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)  # non-strict: explicitly marked partial, not silently exact
        codes = {item["code"] for item in evidence["verification"]["warnings"]}
        self.assertIn("DIRTY_TREE", codes)
        self.assertEqual(evidence["product"]["source_revision"]["dirty_tree_state"], "DIRTY")
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PARTIAL)
        self.assertFalse(evidence["summary"]["exact_verified"])
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.LINKED)
        self.assertEqual(lvgl["confidence"], "MEDIUM")
        self.assertIn("LVGL", self.packages_by_name(spdx))
        rc_strict, _stderr2, _spdx2, evidence2, _ = f.run(strict=True, output=f.repo / "build/sbom/strict.spdx.json", evidence_output=f.repo / "build/sbom/strict-evidence.json")
        self.assertEqual(rc_strict, 1)
        self.assertTrue(any("DIRTY_TREE" in item for item in evidence2["summary"]["strict_violations"]))

    # 13. Unknown dependency inclusion.
    def test_13_unknown_dependency_inclusion(self) -> None:
        f = self.fixture("arm32", compile_commands=False, linker_maps=False)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.UNKNOWN_STATUS)
        self.assertEqual(lvgl["confidence"], "NONE")
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PARTIAL)
        self.assertIn("third_party/lvgl", evidence["summary"]["unknown_components"])
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        missing_codes = {item["code"] for item in evidence["verification"]["missing_evidence"]}
        self.assertIn("COMPILE_COMMANDS_MISSING", missing_codes)
        self.assertIn("LINKER_MAP_MISSING", missing_codes)

    # 14. Path traversal.
    def test_14_path_traversal(self) -> None:
        f = self.fixture("gui")
        outside = self.tmp_root / "outside-artifact.bin"
        outside.write_bytes(b"OUTSIDE FILE MUST NOT BE READ")
        manifest = f.load_manifest()
        manifest["artifacts"][0]["path"] = "../outside-artifact.bin"
        manifest["artifacts"][0]["sha256"] = hashlib.sha256(outside.read_bytes()).hexdigest()
        f.save_manifest(manifest, recompute_identity=False)
        rc, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        codes = {item["code"] for item in evidence["verification"]["conflicts"]}
        self.assertIn("UNSAFE_PATH", codes)
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)
        unsafe_artifact = next(
            item for item in evidence["verification"]["artifacts"]
            if item.get("path") == "../outside-artifact.bin"
        )
        self.assertEqual(unsafe_artifact["status"], "UNSAFE_PATH")
        self.assertIsNone(unsafe_artifact["actual_sha256"])
        self.assertFalse(unsafe_artifact["exists"])
        self.assertNotIn(
            hashlib.sha256(outside.read_bytes()).hexdigest(),
            {item.get("actual_sha256") for item in evidence["verification"]["artifacts"]},
        )
        # Supplemental evidence path traversal is also rejected explicitly.
        f2_repo = self.tmp_root / "repo2"
        f2 = ProductFixture(f2_repo).create("gui")
        f2.evidence_input_path = f2.write_json(
            "build/x86_64-gui/manifests/unsafe-evidence.json",
            {
                "schema_version": 1,
                "synthetic_fixture": True,
                "packaged_files": [
                    {
                        "artifact": f2.build_dir_rel + "/packaged/init_module.bin",
                        "component": "third_party/lvgl",
                        "files": ["../../outside.bin"],
                    }
                ],
            },
        )
        rc2, _stderr2, _spdx2, evidence2, _ = f2.run()
        self.assertEqual(rc2, 1)
        self.assertIn("UNSAFE_PATH", {item["code"] for item in evidence2["verification"]["conflicts"]})

    # 15. Deterministic output.
    def test_15_deterministic_output(self) -> None:
        f = self.fixture("gui")
        rc1, _stderr1, spdx1, evidence1, spdx_text1 = f.run()
        ev_text1 = f.evidence_output_path.read_text(encoding="utf-8")
        self.assertEqual(rc1, 0)
        rc2, _stderr2, spdx2, evidence2, spdx_text2 = f.run()
        ev_text2 = f.evidence_output_path.read_text(encoding="utf-8")
        self.assertEqual(rc2, 0)
        self.assertEqual(spdx_text1, spdx_text2)
        self.assertEqual(ev_text1, ev_text2)
        self.assertEqual(spdx1, spdx2)
        self.assertEqual(evidence1, evidence2)
        # Changing --now changes only the timestamp-driven fields deterministically.
        rc3, _stderr3, spdx3, _evidence3, spdx_text3 = f.run(
            now="2026-12-30T00:00:00Z",
            output=f.repo / "build/sbom/product2.spdx.json",
            evidence_output=f.repo / "build/sbom/product2-evidence.json",
        )
        self.assertEqual(rc3, 0)
        self.assertNotEqual(spdx_text1, spdx_text3)
        self.assertEqual(spdx3["creationInfo"]["created"], "2026-12-30T00:00:00Z")

    # 16. SPDX schema and relationship integrity.
    def test_16_spdx_schema_and_relationship_integrity(self) -> None:
        f = self.fixture("gui")
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        self.assertEqual(gs.validate_spdx_document(spdx), [])
        self.assertEqual(evidence["spdx"]["validation_errors"], [])
        ids = {spdx["SPDXID"]} | {p["SPDXID"] for p in spdx["packages"]}
        self.assertEqual(len(ids), len(spdx["packages"]) + 1)
        self.assertTrue(spdx["documentDescribes"])
        described = spdx["documentDescribes"][0]
        self.assertIn(described, ids)
        for rel in spdx["relationships"]:
            self.assertIn(rel["spdxElementId"], ids)
            self.assertIn(rel["relatedSpdxElement"], ids)
        # Every artifact checksum is the actual artifact file SHA-256, never the
        # source archive checksum from the repository SBOM package.
        repo_pkg = next(p for p in spdx["packages"] if p.get("name") == "LVGL")
        source_archive_sha = repo_pkg["checksums"][0]["checksumValue"]
        for pkg in spdx["packages"]:
            if pkg.get("packageFileName") and pkg.get("primaryPackagePurpose") != "SOURCE":
                actual = f.sha256(pkg["packageFileName"])
                self.assertEqual(pkg["checksums"][0]["checksumValue"], actual)
                self.assertNotEqual(actual, source_archive_sha)
        self.assertTrue(
            any(
                r["spdxElementId"] == "SPDXRef-DOCUMENT"
                and r["relationshipType"] == "DESCRIBES"
                and r["relatedSpdxElement"] == described
                for r in spdx["relationships"]
            )
        )
        self.assertTrue(
            any(
                r["spdxElementId"] == described and r["relationshipType"] == "CONTAINS"
                for r in spdx["relationships"]
            )
        )

    # 17. Product-specific vulnerability assessment.
    def test_17_product_vulnerability_assessment(self) -> None:
        f = self.fixture("gui")
        rc, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        assessment = evidence["vulnerability_assessment"]
        self.assertEqual(assessment["status"], "RUN")
        confirmed = assessment["buckets"]["confirmed_present"]
        tf = next(item for item in confirmed if item["component"] == "third_party/tf-psa-crypto")
        self.assertEqual(tf["result"], "POTENTIALLY_AFFECTED")
        self.assertIn("CVE-2026-115493", tf["advisory_ids"])
        self.assertIn("third_party/tf-psa-crypto", assessment["summary"]["potentially_affected_confirmed_present_components"])
        focused = assessment["focused_tf_psa_crypto_1_2_0"]
        self.assertFalse(focused["product_suppression_applied"])
        self.assertFalse(focused["components"][0]["suppression_applied"])
        self.assertIn("CVE-2026-115493", focused["components"][0]["advisory_assessment"]["advisory_ids"])
        self.assertEqual(focused["components"][0]["product_inclusion_classification"], gps.LINKED)
        self.assertTrue(focused["components"][0]["in_product_spdx"])

        # Headless product: LVGL/TF-PSA are verified excluded, but the TF-PSA
        # advisory assessment is still retained and never suppressed by product profile.
        f2 = ProductFixture(self.tmp_root / "repo-headless").create("arm32")
        rc2, _stderr2, _spdx2, evidence2, _ = f2.run()
        self.assertEqual(rc2, 0)
        assessment2 = evidence2["vulnerability_assessment"]
        excluded = assessment2["buckets"]["verified_excluded"]
        tf_excluded = next(item for item in excluded if item["component"] == "third_party/tf-psa-crypto")
        self.assertEqual(tf_excluded["result"], "POTENTIALLY_AFFECTED")
        self.assertEqual(assessment2["summary"]["potentially_affected_counts"]["verified_excluded"], 1)
        focused2 = assessment2["focused_tf_psa_crypto_1_2_0"]
        self.assertFalse(focused2["product_suppression_applied"])
        self.assertEqual(focused2["components"][0]["product_inclusion_classification"], gps.VERIFIED_EXCLUDED)
        self.assertFalse(focused2["components"][0]["suppression_applied"])
        self.assertEqual(focused2["components"][0]["advisory_assessment"]["result"], "POTENTIALLY_AFFECTED")

    # 18. Strict-mode rejection of incomplete evidence.
    def test_18_strict_mode_rejection_of_incomplete_evidence(self) -> None:
        f = self.fixture("gui", linker_maps=False)
        rc_non_strict, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc_non_strict, 0)
        self.assertEqual(evidence["summary"]["inventory_status"], gps.PARTIAL)
        rc_strict, _stderr2, _spdx2, evidence2, _ = f.run(
            strict=True,
            output=f.repo / "build/sbom/strict-product.spdx.json",
            evidence_output=f.repo / "build/sbom/strict-product-evidence.json",
        )
        self.assertEqual(rc_strict, 1)
        self.assertTrue(evidence2["summary"]["strict_mode"])
        self.assertTrue(evidence2["summary"]["strict_violations"])
        self.assertTrue(any("LINKER_MAP_MISSING" in v for v in evidence2["summary"]["strict_violations"]))
        self.assertTrue(any("PARTIAL" in v for v in evidence2["summary"]["strict_violations"]))
        # Strict mode must reject a planned-only inventory too.
        f2 = ProductFixture(self.tmp_root / "repo-planned").create(
            "arm32",
            selection=[{"component": "third_party/lvgl", "status": "SELECTED"}],
        )
        rc_planned, _stderr3, _spdx3, evidence3, _ = f2.run(strict=True)
        self.assertEqual(rc_planned, 1)
        self.assertEqual(evidence3["summary"]["inventory_status"], gps.PLANNED_ONLY)
        self.assertTrue(any("PLANNED_ONLY" in v for v in evidence3["summary"]["strict_violations"]))

    # Step 10: contrasting profiles in one explicit test.
    def test_contrasting_profiles_gui_x86_64_and_headless_arm32(self) -> None:
        gui = ProductFixture(self.tmp_root / "repo-gui-contrast").create("gui")
        rc_gui, _stderr_gui, _spdx_gui, evidence_gui, _ = gui.run()
        self.assertEqual(rc_gui, 0)
        self.assertEqual(evidence_gui["product"]["architecture"], "x86_64")
        self.assertEqual(evidence_gui["product"]["memory_model"], "MMU_FULL")
        self.assertTrue(evidence_gui["synthetic_fixture"])
        self.assertIn("third_party/lvgl", evidence_gui["summary"]["confirmed_present_components"])
        self.assertIn("third_party/tf-psa-crypto", evidence_gui["summary"]["confirmed_present_components"])

        arm = ProductFixture(self.tmp_root / "repo-arm-contrast").create("arm32")
        rc_arm, _stderr_arm, _spdx_arm, evidence_arm, _ = arm.run()
        self.assertEqual(rc_arm, 0)
        self.assertEqual(evidence_arm["product"]["architecture"], "arm32")
        self.assertEqual(evidence_arm["product"]["memory_model"], "MPU_ONLY")
        self.assertTrue(evidence_arm["synthetic_fixture"])
        self.assertEqual(evidence_arm["summary"]["confirmed_present_components"], [])
        self.assertIn("third_party/lvgl", evidence_arm["summary"]["verified_excluded_components"])
        self.assertIn("third_party/tf-psa-crypto", evidence_arm["summary"]["verified_excluded_components"])
        self.assertNotEqual(
            evidence_gui["summary"]["inventory_status"],
            "PLANNED_ONLY",
        )

    # Additional supporting checks: packaged attribution and explicit selection conflict.
    def test_packaged_component_mapping(self) -> None:
        f = self.fixture("gui", lvgl_mode="excluded", packaged_lvgl=True)
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 0)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.PACKAGED)
        self.assertIn(f"{f.build_dir_rel}/packaged/init_module.bin", lvgl["packaged_artifacts"])
        self.assertIn("LVGL", self.packages_by_name(spdx))
        package_map = next(
            item for item in evidence["artifact_component_map"]
            if item["artifact"] == f"{f.build_dir_rel}/packaged/init_module.bin"
        )
        self.assertTrue(
            any(
                c["component"] == "third_party/lvgl" and c["classification"] == gps.PACKAGED
                for c in package_map["components"]
            )
        )

    def test_exclusion_contradicting_link_evidence_is_conflict(self) -> None:
        f = self.fixture(
            "gui",
            selection=[
                {
                    "component": "third_party/lvgl",
                    "status": "EXCLUDED",
                    "switch": "BHARAT_UI_LVGL",
                    "value": "OFF",
                    "evidence": "Synthetic contradictory exclusion evidence.",
                }
            ],
        )
        rc, _stderr, spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        lvgl = self.classification(evidence, "third_party/lvgl")
        self.assertEqual(lvgl["classification"], gps.CONFLICTING_EVIDENCE)
        self.assertIn("EXCLUSION_CONTRADICTS_BUILD_EVIDENCE", {c["code"] for c in lvgl["conflicts"]})
        self.assertNotIn("LVGL", self.packages_by_name(spdx))
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)

    def test_manifest_schema_version_rejected_fatally(self) -> None:
        f = self.fixture("gui")
        manifest = f.load_manifest()
        manifest["schema_version"] = 2
        f.save_manifest(manifest, recompute_identity=False)
        rc, stderr, _spdx, _evidence, _ = f.run()
        self.assertEqual(rc, 2)
        self.assertIn("schema_version", stderr)

    def test_product_identity_mismatch_is_conflict(self) -> None:
        f = self.fixture("gui")
        manifest = f.load_manifest()
        manifest["product_identity_sha256"] = "f" * 64
        f.save_manifest(manifest, recompute_identity=False)
        rc, _stderr, _spdx, evidence, _ = f.run()
        self.assertEqual(rc, 1)
        self.assertIn("PRODUCT_IDENTITY_MISMATCH", {c["code"] for c in evidence["verification"]["conflicts"]})
        self.assertEqual(evidence["summary"]["inventory_status"], gps.INVENTORY_CONFLICTING)


if __name__ == "__main__":
    unittest.main()
