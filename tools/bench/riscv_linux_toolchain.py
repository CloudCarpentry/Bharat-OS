#!/usr/bin/env python3
"""Reproduce and validate the scalar RISC-V 64 Linux cross-toolchain."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Iterable


class ToolchainError(RuntimeError):
    pass


def _run(command: list[str]) -> subprocess.CompletedProcess[str]:
    try:
        return subprocess.run(
            command,
            check=False,
            capture_output=True,
            text=True,
            errors="replace",
            timeout=30,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise ToolchainError(f"Cannot execute {' '.join(command)}: {exc}") from exc


def resolve_compiler(explicit: str | None = None) -> str:
    candidates = [explicit] if explicit else [os.environ.get("BHARAT_RISCV64_LINUX_CC")]
    candidates = [candidate for candidate in candidates if candidate]
    candidates.append("riscv64-linux-gnu-gcc")
    seen: set[str] = set()
    for candidate in candidates:
        if candidate in seen:
            continue
        seen.add(candidate)
        path = shutil.which(candidate)
        if path:
            return str(Path(path).resolve())
    raise ToolchainError(
        "RISC-V 64 scalar compiler not found; install gcc-riscv64-linux-gnu "
        "and libc6-dev-riscv64-cross, or set BHARAT_RISCV64_LINUX_CC"
    )


def resolve_tool(name: str, explicit: str | None = None) -> str:
    candidates: Iterable[str]
    if explicit:
        candidates = (explicit, name)
    else:
        candidates = (name,)
    for candidate in candidates:
        path = shutil.which(candidate)
        if path:
            return str(Path(path).resolve())
    raise ToolchainError(f"Required RISC-V inspection tool not found: {name}")


def compiler_provenance(compiler: str) -> dict[str, str]:
    version = _run([compiler, "--version"])
    dumpmachine = _run([compiler, "-dumpmachine"])
    sysroot = _run([compiler, "-print-sysroot"])
    if version.returncode != 0:
        raise ToolchainError(
            f"RISC-V compiler is unusable: {compiler} --version exited {version.returncode}"
        )
    return {
        "compiler": compiler,
        "version": version.stdout.strip().splitlines()[0] if version.stdout else "unknown",
        "target": dumpmachine.stdout.strip() if dumpmachine.returncode == 0 else "unknown",
        "sysroot": sysroot.stdout.strip() if sysroot.returncode == 0 else "unknown",
        "isa": "rv64gc",
        "abi": "lp64d",
        "libc": "GNU static libc (scalar compatibility must be validated from the final ELF)",
    }


def inspect_scalar_binary(
    binary: Path,
    compiler: str,
    readelf: str,
    objdump: str,
) -> dict[str, object]:
    if not binary.is_file():
        raise ToolchainError(f"RISC-V executable is missing: {binary}")
    provenance = compiler_provenance(compiler)
    attributes = _run([readelf, "-A", str(binary)])
    program_headers = _run([readelf, "-l", str(binary)])
    dynamic = _run([readelf, "-d", str(binary)])
    disassembly = _run([objdump, "-d", "--no-show-raw-insn", str(binary)])
    for label, result in (
        ("readelf attributes", attributes),
        ("readelf program headers", program_headers),
        ("readelf dynamic section", dynamic),
        ("objdump disassembly", disassembly),
    ):
        if result.returncode != 0:
            raise ToolchainError(
                f"{label} failed for {binary}: {result.stderr.strip() or result.stdout.strip()}"
            )

    isa_match = re.search(r'Tag_RISCV_arch:\s*"([^"]+)"', attributes.stdout)
    isa = isa_match.group(1) if isa_match else None
    if not isa:
        raise ToolchainError(
            f"{binary} has no Tag_RISCV_arch; it cannot be proven scalar-compatible"
        )
    vector_tokens = re.findall(
        r"(?:_v1p0|_zve[A-Za-z0-9]*|_zvl[A-Za-z0-9]*)",
        isa,
        flags=re.IGNORECASE,
    )
    if vector_tokens:
        raise ToolchainError(
            f"Unsupported RVV ISA attribute in {binary}: {isa}; vector tokens: "
            + ", ".join(sorted(set(vector_tokens)))
        )

    if re.search(r"\bINTERP\b", program_headers.stdout):
        raise ToolchainError(
            f"{binary} is dynamically linked (ELF interpreter present); a static libc is required"
        )
    needed = re.findall(r"\(NEEDED\).*?\[(.+?)\]", dynamic.stdout)
    if needed:
        raise ToolchainError(
            f"{binary} requires linked shared libraries: {', '.join(sorted(set(needed)))}"
        )

    vector_mnemonics = re.findall(
        r"^\s*[0-9a-f]+:\s+(v(?:l|s|m|set|ext|compress|cpop)[a-z0-9.]*)\b",
        disassembly.stdout,
        flags=re.IGNORECASE | re.MULTILINE,
    )
    vector_mnemonics = sorted(set(vector_mnemonics))
    if vector_mnemonics:
        raise ToolchainError(
            f"{binary} contains RVV instructions; unsupported instructions: "
            + ", ".join(vector_mnemonics)
        )

    macros = _run(
        [
            compiler,
            "-dM",
            "-E",
            "-march=rv64gc",
            "-mabi=lp64d",
            "-x",
            "c",
            "/dev/null",
        ]
    )
    if macros.returncode == 0 and "__riscv_vector" in macros.stdout:
        raise ToolchainError(
            f"{compiler} unexpectedly enables RVV even with -march=rv64gc"
        )

    return {
        "status": "PASS",
        "compiler": provenance,
        "isa_attribute": isa,
        "dynamic": bool(needed),
        "linked_libraries": needed,
        "vector_instructions": [],
    }


def compile_and_validate(
    source: Path,
    output: Path,
    compiler: str,
    readelf: str,
    objdump: str,
) -> dict[str, object]:
    result = _run(
        [
            compiler,
            "-O2",
            "-static",
            "-pthread",
            "-march=rv64gc",
            "-mabi=lp64d",
            "-Wall",
            "-Wextra",
            "-Werror",
            str(source),
            "-o",
            str(output),
        ]
    )
    if result.returncode != 0:
        raise ToolchainError(
            f"Scalar RISC-V 64 link failed:\n{result.stderr.strip() or result.stdout.strip()}"
        )
    return inspect_scalar_binary(output, compiler, readelf, objdump)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest="command", required=True)
    inspect = subcommands.add_parser("inspect")
    inspect.add_argument("--binary", type=Path, required=True)
    inspect.add_argument("--compiler", default=None)
    inspect.add_argument("--readelf", default=None)
    inspect.add_argument("--objdump", default=None)
    compile_parser = subcommands.add_parser("compile")
    compile_parser.add_argument("--source", type=Path, required=True)
    compile_parser.add_argument("--output", type=Path, required=True)
    compile_parser.add_argument("--compiler", default=None)
    compile_parser.add_argument("--readelf", default=None)
    compile_parser.add_argument("--objdump", default=None)
    args = parser.parse_args(argv)
    try:
        compiler = resolve_compiler(args.compiler)
        readelf = resolve_tool(
            "riscv64-linux-gnu-readelf",
            args.readelf or "riscv64-linux-gnu-readelf",
        )
        objdump = resolve_tool(
            "riscv64-linux-gnu-objdump",
            args.objdump or "riscv64-linux-gnu-objdump",
        )
        if args.command == "inspect":
            report = inspect_scalar_binary(args.binary, compiler, readelf, objdump)
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            report = compile_and_validate(
                args.source, args.output, compiler, readelf, objdump
            )
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0
    except ToolchainError as exc:
        print(f"BLOCKED: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
