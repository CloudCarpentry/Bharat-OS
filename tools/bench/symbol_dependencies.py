#!/usr/bin/env python3
"""Read-only host-side undefined symbol and freestanding dependency analyzer (FB-013).

Analyzes ELF32/ELF64 artifacts (relocatable objects, static executables,
dynamic executables, shared objects) and static archives (.a), classifies
external symbol dependencies into informational families, evaluates optional
user-supplied allow/deny policies, and compares baseline vs. candidate builds.

Never executes inspected binaries.

Exit codes:
  0  Analysis/comparison completed and configured policies satisfied.
  1  Explicit dependency policy or regression threshold violated.
  2  Missing, unsupported, invalid, or insufficient inspection evidence.
"""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Set, Tuple

EXIT_OK = 0
EXIT_POLICY_VIOLATION = 1
EXIT_INVALID_OR_INSUFFICIENT = 2

ELF_MAGIC = b"\x7fELF"
AR_MAGIC = b"!<arch>\n"
THIN_AR_MAGIC = b"!<thin>\n"

ELFCLASS32 = 1
ELFCLASS64 = 2
ELFDATA2LSB = 1
ELFDATA2MSB = 2

ET_REL = 1
ET_EXEC = 2
ET_DYN = 3

EM_ARM = 40
EM_X86_64 = 62
EM_AARCH64 = 183
EM_RISCV = 243

PT_DYNAMIC = 2
PT_INTERP = 3

SHT_SYMTAB = 2
SHT_DYNAMIC = 6
SHT_DYNSYM = 11

ARCH_BY_CLASS_MACHINE: Dict[Tuple[int, int], str] = {
    (ELFCLASS64, EM_X86_64): "x86_64",
    (ELFCLASS64, EM_AARCH64): "arm64",
    (ELFCLASS32, EM_ARM): "arm32",
    (ELFCLASS64, EM_RISCV): "riscv64",
    (ELFCLASS32, EM_RISCV): "riscv32",
}

NM_CANDIDATES_BY_ARCH: Dict[str, Tuple[str, ...]] = {
    "x86_64": ("llvm-nm", "x86_64-linux-gnu-nm", "nm"),
    "arm64": ("llvm-nm", "aarch64-linux-gnu-nm", "nm"),
    "arm32": ("llvm-nm", "arm-none-eabi-nm", "arm-linux-gnueabihf-nm", "nm"),
    "riscv64": ("llvm-nm", "riscv64-linux-gnu-nm", "riscv64-unknown-elf-nm", "nm"),
    "riscv32": ("llvm-nm", "riscv32-unknown-elf-nm", "riscv64-linux-gnu-nm", "nm"),
}
DEFAULT_NM_CANDIDATES: Tuple[str, ...] = ("llvm-nm", "nm")

DEFAULT_TIMEOUT_SECONDS = 30

# Informational dependency families. Classification alone never forbids a symbol.
CATEGORY_ORDER: Tuple[str, ...] = (
    "c_stdlib",
    "memory_allocation",
    "compiler_arithmetic",
    "arm_eabi",
    "atomic",
    "posix_threading",
    "cpp_runtime",
    "stack_protection",
    "dynamic_loading",
    "bharat_os_native",
    "unclassified_external",
)

MEMORY_ALLOCATION_SYMBOLS = frozenset({
    "malloc", "calloc", "realloc", "reallocarray", "free", "cfree",
    "aligned_alloc", "posix_memalign", "memalign", "valloc", "pvalloc",
    "mmap", "mmap2", "mmap64", "munmap", "mremap", "mprotect", "brk", "sbrk",
    "kmalloc", "kzalloc", "kcalloc", "krealloc", "kfree", "vmalloc", "vfree",
    "bh_kmalloc", "bh_kfree",
})

C_STDLIB_SYMBOLS = frozenset({
    "printf", "fprintf", "sprintf", "snprintf", "vprintf", "vfprintf",
    "vsprintf", "vsnprintf", "puts", "fputs", "putchar", "fputc", "getchar",
    "fgets", "fread", "fwrite", "fopen", "fclose", "fflush", "fseek", "ftell",
    "strlen", "strnlen", "strcmp", "strncmp", "strcasecmp", "strncasecmp",
    "strcpy", "strncpy", "strcat", "strncat", "strchr", "strrchr", "strstr",
    "strdup", "strndup", "strtok", "strtok_r", "strerror",
    "memcpy", "memmove", "memset", "memcmp", "memchr",
    "atoi", "atol", "atoll", "strtol", "strtoul", "strtoll", "strtoull",
    "qsort", "bsearch", "abort", "exit", "_exit", "_Exit", "atexit",
    "errno", "__errno_location", "__assert_fail", "raise", "signal",
    "getopt", "getenv", "setenv", "time", "clock_gettime", "gettimeofday",
    "nanosleep", "usleep", "sleep", "read", "write", "open", "close", "lseek",
    "ioctl", "stat", "fstat", "poll", "select",
})

POSIX_THREADING_SYMBOLS = frozenset({
    "sem_init", "sem_wait", "sem_trywait", "sem_timedwait", "sem_post",
    "sem_destroy", "sched_yield", "sched_setaffinity", "sched_getaffinity",
    "sched_get_priority_max", "sched_get_priority_min",
})

STACK_PROTECTION_SYMBOLS = frozenset({
    "__stack_chk_fail", "__stack_chk_fail_local", "__stack_chk_guard",
})

DYNAMIC_LOADING_SYMBOLS = frozenset({
    "dlopen", "dlsym", "dlvsym", "dlclose", "dlerror", "dladdr", "dlinfo",
    "_dl_sym", "_dl_addr",
})

COMPILER_ARITHMETIC_PREFIXES = (
    "__div", "__udiv", "__mod", "__umod", "__mul", "__umul",
    "__ashl", "__ashr", "__lshr", "__clz", "__ctz", "__ffs",
    "__parity", "__popcount", "__bswap", "__addsf", "__adddf",
    "__subsf", "__subdf", "__mulsf", "__muldf", "__divsf", "__divdf",
    "__extendsf", "__truncdf", "__fix", "__float", "__cmp", "__unord",
    "__eqsf", "__nesf", "__ltsf", "__lesf", "__gtsf", "__gesf",
    "__eqdf", "__nedf", "__ltdf", "__ledf", "__gtdf", "__gedf",
    "__powi", "__neg", "__absv", "__addv", "__subv", "__mulv",
)


class AnalysisError(Exception):
    """Raised when inspection cannot proceed or evidence is insufficient (exit code 2)."""


@dataclass(frozen=True)
class ArtifactMetadata:
    path: str
    sha256: str
    size_bytes: int
    artifact_type: str  # relocatable | static_executable | dynamic_executable | shared_object | static_archive
    elf_class: Optional[int] = None
    architecture: Optional[str] = None
    has_symtab: bool = False
    has_dynsym: bool = False
    has_dynamic: bool = False
    has_interp: bool = False
    stripped: bool = False
    archive_members_hint: Tuple[str, ...] = ()


@dataclass(frozen=True)
class SymbolEntry:
    name: str
    kind: str  # defined | strong_undefined | weak_undefined
    nm_type: str
    category: str
    member: Optional[str] = None
    dynamic: bool = False

    def to_dict(self) -> Dict[str, Any]:
        data: Dict[str, Any] = {
            "name": self.name,
            "kind": self.kind,
            "nm_type": self.nm_type,
            "category": self.category,
            "dynamic": self.dynamic,
        }
        if self.member is not None:
            data["member"] = self.member
        return data


@dataclass(frozen=True)
class PolicyConfig:
    allow: Tuple[str, ...] = ()
    deny: Tuple[str, ...] = ()
    strict_freestanding: bool = False
    policy_file: Optional[str] = None


@dataclass(frozen=True)
class PolicyViolation:
    symbol: str
    rule: str
    reason: str
    kind: str
    category: str
    member: Optional[str] = None

    def to_dict(self) -> Dict[str, Any]:
        data: Dict[str, Any] = {
            "symbol": self.symbol,
            "rule": self.rule,
            "reason": self.reason,
            "kind": self.kind,
            "category": self.category,
        }
        if self.member is not None:
            data["member"] = self.member
        return data


def classify_symbol(name: str) -> str:
    """Classify a symbol name into an informational dependency category."""
    base = name.split("@", 1)[0]
    if base.startswith("__aeabi_"):
        return "arm_eabi"
    if base.startswith(("__atomic_", "__sync_")):
        return "atomic"
    if base in STACK_PROTECTION_SYMBOLS:
        return "stack_protection"
    if base in MEMORY_ALLOCATION_SYMBOLS:
        return "memory_allocation"
    if base.startswith("pthread_") or base in POSIX_THREADING_SYMBOLS:
        return "posix_threading"
    if base in DYNAMIC_LOADING_SYMBOLS or base.startswith("_dl_"):
        return "dynamic_loading"
    if base.startswith(("_Z", "__cxa_", "__gxx_", "_Unwind_")):
        return "cpp_runtime"
    if base in C_STDLIB_SYMBOLS:
        return "c_stdlib"
    if base.startswith(COMPILER_ARITHMETIC_PREFIXES):
        return "compiler_arithmetic"
    if base.startswith(("bh_", "bharat_", "hal_", "arch_", "cap_", "urpc_")):
        return "bharat_os_native"
    return "unclassified_external"


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def _parse_ar_members(data: bytes) -> Tuple[str, ...]:
    """Parse member names from a standard Unix ar archive."""
    if not data.startswith((AR_MAGIC, THIN_AR_MAGIC)):
        return ()
    pos = len(AR_MAGIC)
    longnames: bytes = b""
    members: List[str] = []
    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        if header[58:60] != b"`\n":
            break
        raw_name = header[0:16].decode("ascii", errors="replace").rstrip(" ")
        size_str = header[48:58].decode("ascii", errors="replace").strip()
        try:
            member_size = int(size_str)
        except ValueError:
            break
        body_start = pos + 60
        body_end = body_start + member_size
        if body_end > len(data):
            break
        if raw_name == "//":
            longnames = data[body_start:body_end]
        elif raw_name in ("/", "/SYM64/"):
            pass
        else:
            name = raw_name
            if raw_name.startswith("/") and raw_name[1:].isdigit() and longnames:
                offset = int(raw_name[1:])
                if offset < len(longnames):
                    end_idx = longnames.find(b"/\n", offset)
                    if end_idx == -1:
                        end_idx = longnames.find(b"\n", offset)
                    if end_idx == -1:
                        end_idx = len(longnames)
                    name = longnames[offset:end_idx].decode("ascii", errors="replace").rstrip("/")
            else:
                name = raw_name.rstrip("/")
            if name:
                members.append(name)
        pos = body_end + (member_size % 2)
    return tuple(members)


def inspect_artifact_metadata(path: Path) -> ArtifactMetadata:
    """Read-only inspection of ELF or ar archive headers."""
    if not path.exists():
        raise AnalysisError(f"Artifact does not exist: {path}")
    if not path.is_file():
        raise AnalysisError(f"Artifact is not a regular file: {path}")
    size = path.stat().st_size
    if size == 0:
        raise AnalysisError(f"Artifact is empty: {path}")

    data = path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()

    if data.startswith((AR_MAGIC, THIN_AR_MAGIC)):
        members = _parse_ar_members(data)
        return ArtifactMetadata(
            path=str(path),
            sha256=sha256,
            size_bytes=size,
            artifact_type="static_archive",
            archive_members_hint=members,
        )

    if len(data) < 52 or not data.startswith(ELF_MAGIC):
        raise AnalysisError(f"Unsupported or invalid artifact format (not ELF or ar archive): {path}")

    ei_class = data[4]
    ei_data = data[5]
    if ei_class not in (ELFCLASS32, ELFCLASS64):
        raise AnalysisError(f"Invalid ELF class ({ei_class}) in {path}")
    if ei_data not in (ELFDATA2LSB, ELFDATA2MSB):
        raise AnalysisError(f"Invalid ELF data encoding ({ei_data}) in {path}")

    endian = "<" if ei_data == ELFDATA2LSB else ">"
    if ei_class == ELFCLASS32:
        if len(data) < 52:
            raise AnalysisError(f"Truncated ELF32 header in {path}")
        (e_type, e_machine, _e_ver, _e_entry, e_phoff, e_shoff,
         _e_flags, _e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum,
         _e_shstrndx) = struct.unpack(endian + "HHIIIIIHHHHHH", data[16:52])
    else:
        if len(data) < 64:
            raise AnalysisError(f"Truncated ELF64 header in {path}")
        (e_type, e_machine, _e_ver, _e_entry, e_phoff, e_shoff,
         _e_flags, _e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum,
         _e_shstrndx) = struct.unpack(endian + "HHIQQQIHHHHHH", data[16:64])

    arch = ARCH_BY_CLASS_MACHINE.get((ei_class, e_machine))
    if arch is None:
        raise AnalysisError(
            f"Unsupported ELF architecture (class={ei_class}, machine={e_machine}) in {path}"
        )

    has_dynamic = False
    has_interp = False
    if e_phoff and e_phnum and e_phentsize:
        for idx in range(e_phnum):
            off = e_phoff + idx * e_phentsize
            if off + 4 > len(data):
                break
            p_type = struct.unpack(endian + "I", data[off:off + 4])[0]
            if p_type == PT_DYNAMIC:
                has_dynamic = True
            elif p_type == PT_INTERP:
                has_interp = True

    has_symtab = False
    has_dynsym = False
    if e_shoff and e_shnum and e_shentsize:
        for idx in range(e_shnum):
            off = e_shoff + idx * e_shentsize
            if off + 8 > len(data):
                break
            sh_type = struct.unpack(endian + "II", data[off:off + 8])[1]
            if sh_type == SHT_SYMTAB:
                has_symtab = True
            elif sh_type == SHT_DYNSYM:
                has_dynsym = True
            elif sh_type == SHT_DYNAMIC:
                has_dynamic = True

    if e_type == ET_REL:
        artifact_type = "relocatable"
    elif e_type == ET_EXEC:
        artifact_type = "dynamic_executable" if (has_dynamic or has_interp) else "static_executable"
    elif e_type == ET_DYN:
        artifact_type = "dynamic_executable" if has_interp else "shared_object"
    else:
        raise AnalysisError(f"Unsupported ELF type ({e_type}) in {path}")

    stripped = not has_symtab
    return ArtifactMetadata(
        path=str(path),
        sha256=sha256,
        size_bytes=size,
        artifact_type=artifact_type,
        elf_class=32 if ei_class == ELFCLASS32 else 64,
        architecture=arch,
        has_symtab=has_symtab,
        has_dynsym=has_dynsym,
        has_dynamic=has_dynamic,
        has_interp=has_interp,
        stripped=stripped,
    )


def resolve_nm_tool(explicit_nm: Optional[str], arch: Optional[str]) -> str:
    """Select an nm-compatible inspection tool without guessing silently."""
    if explicit_nm:
        found = shutil.which(explicit_nm)
        if not found:
            p = Path(explicit_nm)
            if p.is_file():
                return str(p)
            raise AnalysisError(f"Specified inspection tool not found: {explicit_nm}")
        return found

    candidates = NM_CANDIDATES_BY_ARCH.get(arch or "", DEFAULT_NM_CANDIDATES)
    for name in candidates:
        found = shutil.which(name)
        if found:
            return found
    raise AnalysisError(
        f"No compatible nm inspection tool found in PATH (tried: {', '.join(candidates)})"
    )


def run_nm(
    tool: str,
    artifact: Path,
    dynamic: bool = False,
    timeout: int = DEFAULT_TIMEOUT_SECONDS,
) -> str:
    """Execute nm read-only with bounded timeout."""
    cmd = [tool, "--format=bsd", "--portability" if False else "-p"]
    # Use standard POSIX/GNU/LLVM nm flags: -P (portable) or default BSD format.
    # Default BSD output is easiest to parse across both llvm-nm and GNU nm.
    cmd = [tool]
    if dynamic:
        cmd.append("-D")
    cmd.append(str(artifact))
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise AnalysisError(f"Inspection tool timed out after {timeout}s: {' '.join(cmd)}") from exc
    except OSError as exc:
        raise AnalysisError(f"Failed to invoke inspection tool {tool}: {exc}") from exc

    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or "").strip()
        raise AnalysisError(f"Inspection tool {tool} failed (exit {proc.returncode}): {err}")
    return proc.stdout


_NM_SYM_LINE_RE = re.compile(r"^(?:[0-9a-fA-Fx]+\s+|\s+)?([A-Za-z?])\s+([^\s]+)(?:\s.*)?$")


def parse_nm_output(output: str, dynamic: bool = False) -> Tuple[List[SymbolEntry], List[str]]:
    """Parse BSD-format nm output into SymbolEntry records and observed archive members."""
    symbols: List[SymbolEntry] = []
    members: List[str] = []
    seen_members: Set[str] = set()
    current_member: Optional[str] = None

    for raw_line in output.splitlines():
        line = raw_line.rstrip()
        if not line.strip():
            continue
        stripped = line.strip()
        if stripped.endswith(":") and " " not in stripped[:-1]:
            member_name = stripped[:-1]
            # nm prints "<file>:" or "<member.o>:"
            current_member = Path(member_name).name
            if current_member not in seen_members:
                seen_members.add(current_member)
                members.append(current_member)
            continue

        m = _NM_SYM_LINE_RE.match(line)
        if not m:
            continue
        nm_type, sym_name = m.group(1), m.group(2)
        if nm_type == "U":
            kind = "strong_undefined"
        elif nm_type in ("w", "v"):
            kind = "weak_undefined"
        else:
            kind = "defined"

        symbols.append(
            SymbolEntry(
                name=sym_name,
                kind=kind,
                nm_type=nm_type,
                category=classify_symbol(sym_name),
                member=current_member,
                dynamic=dynamic,
            )
        )

    return symbols, sorted(members)


def load_policy(
    allow_rules: Sequence[str],
    deny_rules: Sequence[str],
    policy_path: Optional[Path],
    strict_freestanding: bool,
) -> PolicyConfig:
    allow = list(allow_rules)
    deny = list(deny_rules)
    strict = strict_freestanding
    policy_file_str: Optional[str] = None

    if policy_path is not None:
        if not policy_path.is_file():
            raise AnalysisError(f"Policy file not found: {policy_path}")
        try:
            raw = json.loads(policy_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise AnalysisError(f"Invalid policy JSON ({policy_path}): {exc}") from exc
        if not isinstance(raw, dict):
            raise AnalysisError(f"Policy file must contain a JSON object: {policy_path}")
        for key, target in (("allow", allow), ("deny", deny)):
            if key in raw:
                val = raw[key]
                if not isinstance(val, list) or not all(isinstance(x, str) for x in val):
                    raise AnalysisError(f"Policy '{key}' must be a list of strings")
                target.extend(val)
        if "strict_freestanding" in raw:
            if not isinstance(raw["strict_freestanding"], bool):
                raise AnalysisError("Policy 'strict_freestanding' must be a boolean")
            strict = strict or raw["strict_freestanding"]
        policy_file_str = str(policy_path)

    return PolicyConfig(
        allow=tuple(sorted(set(allow))),
        deny=tuple(sorted(set(deny))),
        strict_freestanding=strict,
        policy_file=policy_file_str,
    )


def _rule_matches(pattern: str, symbol_name: str) -> bool:
    if pattern.startswith("re:"):
        try:
            return re.fullmatch(pattern[3:], symbol_name) is not None
        except re.error as exc:
            raise AnalysisError(f"Invalid regex policy pattern '{pattern}': {exc}") from exc
    if any(ch in pattern for ch in "*?["):
        return fnmatch.fnmatchcase(symbol_name, pattern)
    return symbol_name == pattern


def evaluate_policy(
    metadata: ArtifactMetadata,
    undefined_symbols: Sequence[SymbolEntry],
    policy: PolicyConfig,
) -> Tuple[List[PolicyViolation], List[str]]:
    """Evaluate allow/deny rules (deny takes precedence) and optional strict freestanding mode."""
    violations: List[PolicyViolation] = []
    notes: List[str] = []

    strict_applies = policy.strict_freestanding and metadata.artifact_type == "static_executable"
    if policy.strict_freestanding and not strict_applies:
        notes.append(
            f"strict_freestanding skipped for artifact type '{metadata.artifact_type}' "
            "(applies only to final static_executable artifacts)"
        )

    for sym in undefined_symbols:
        matched_deny = next((r for r in policy.deny if _rule_matches(r, sym.name)), None)
        if matched_deny is not None:
            violations.append(
                PolicyViolation(
                    symbol=sym.name,
                    rule=matched_deny,
                    reason="matched explicit deny rule",
                    kind=sym.kind,
                    category=sym.category,
                    member=sym.member,
                )
            )
            continue

        if strict_applies and sym.kind == "strong_undefined":
            matched_allow = any(_rule_matches(r, sym.name) for r in policy.allow)
            if not matched_allow:
                violations.append(
                    PolicyViolation(
                        symbol=sym.name,
                        rule="<strict_freestanding>",
                        reason="strong undefined symbol in final freestanding executable not in allowlist",
                        kind=sym.kind,
                        category=sym.category,
                        member=sym.member,
                    )
                )

    violations.sort(key=lambda v: (v.symbol, v.rule, v.member or ""))
    return violations, notes


def analyze_artifact(
    artifact_path: Path,
    policy: PolicyConfig,
    explicit_nm: Optional[str] = None,
    timeout: int = DEFAULT_TIMEOUT_SECONDS,
) -> Dict[str, Any]:
    """Run full read-only symbol dependency analysis on one artifact."""
    metadata = inspect_artifact_metadata(artifact_path)
    nm_tool = resolve_nm_tool(explicit_nm, metadata.architecture)

    limitations: List[str] = []
    all_symbols: List[SymbolEntry] = []
    archive_members: List[str] = list(metadata.archive_members_hint)

    if metadata.artifact_type != "static_archive" and metadata.stripped and not metadata.has_dynsym:
        raise AnalysisError(
            f"Artifact {artifact_path} is stripped and has neither .symtab nor .dynsym; "
            "cannot prove absence of symbol dependencies"
        )

    if metadata.artifact_type == "static_archive" or metadata.has_symtab:
        nm_out = run_nm(nm_tool, artifact_path, dynamic=False, timeout=timeout)
        parsed, parsed_members = parse_nm_output(nm_out, dynamic=False)
        all_symbols.extend(parsed)
        if parsed_members:
            archive_members = sorted(set(archive_members) | set(parsed_members))
    elif metadata.stripped:
        limitations.append(
            "Static .symtab is stripped; only .dynsym dynamic symbols were inspected."
        )

    if metadata.has_dynsym and metadata.artifact_type in ("dynamic_executable", "shared_object"):
        dyn_out = run_nm(nm_tool, artifact_path, dynamic=True, timeout=timeout)
        dyn_parsed, _ = parse_nm_output(dyn_out, dynamic=True)
        all_symbols.extend(dyn_parsed)

    symbol_table_available = metadata.has_symtab or metadata.has_dynsym or (
        metadata.artifact_type == "static_archive" and len(all_symbols) > 0
    )
    if metadata.artifact_type == "static_archive" and not symbol_table_available:
        raise AnalysisError(
            f"Static archive {artifact_path} yielded no readable member symbols"
        )

    # Deduplicate identically scoped symbols deterministically
    dedup: Dict[Tuple[str, str, Optional[str], bool], SymbolEntry] = {}
    for entry in all_symbols:
        key = (entry.name, entry.kind, entry.member, entry.dynamic)
        dedup[key] = entry
    sorted_symbols = sorted(
        dedup.values(),
        key=lambda s: (s.kind, s.name, s.member or "", s.dynamic),
    )

    defined = [s for s in sorted_symbols if s.kind == "defined"]
    strong_undef = [s for s in sorted_symbols if s.kind == "strong_undefined"]
    weak_undef = [s for s in sorted_symbols if s.kind == "weak_undefined"]
    undefined = sorted(
        strong_undef + weak_undef,
        key=lambda s: (s.name, s.kind, s.member or "", s.dynamic),
    )

    by_category: Dict[str, List[Dict[str, Any]]] = {}
    for cat in CATEGORY_ORDER:
        items = [s.to_dict() for s in undefined if s.category == cat]
        if items:
            by_category[cat] = items

    violations, policy_notes = evaluate_policy(metadata, undefined, policy)
    limitations.extend(policy_notes)

    return {
        "schema_version": 1,
        "artifact": {
            "path": metadata.path,
            "sha256": metadata.sha256,
            "size_bytes": metadata.size_bytes,
            "type": metadata.artifact_type,
            "elf_class": metadata.elf_class,
            "architecture": metadata.architecture,
            "stripped": metadata.stripped,
            "has_symtab": metadata.has_symtab,
            "has_dynsym": metadata.has_dynsym,
            "symbol_table_available": symbol_table_available,
            "archive_members": sorted(set(archive_members)),
        },
        "inspection": {
            "tool": nm_tool,
            "read_only": True,
        },
        "summary": {
            "defined_count": len(defined),
            "undefined_total": len(undefined),
            "strong_undefined_count": len(strong_undef),
            "weak_undefined_count": len(weak_undef),
            "policy_violation_count": len(violations),
        },
        "undefined_by_category": by_category,
        "undefined_symbols": [s.to_dict() for s in undefined],
        "defined_symbols_count": len(defined),
        "policy": {
            "allow": list(policy.allow),
            "deny": list(policy.deny),
            "strict_freestanding": policy.strict_freestanding,
            "policy_file": policy.policy_file,
        },
        "policy_violations": [v.to_dict() for v in violations],
        "limitations": sorted(set(limitations)),
    }


def _symbol_map(report: Dict[str, Any]) -> Dict[str, Dict[str, Any]]:
    """Aggregate undefined symbols by name (strong overrides weak if both appear across members)."""
    result: Dict[str, Dict[str, Any]] = {}
    for entry in report["undefined_symbols"]:
        name = entry["name"]
        existing = result.get(name)
        if existing is None:
            result[name] = {
                "name": name,
                "kind": entry["kind"],
                "category": entry["category"],
                "members": sorted({entry["member"]} if entry.get("member") else set()),
            }
        else:
            if entry["kind"] == "strong_undefined":
                existing["kind"] = "strong_undefined"
            if entry.get("member"):
                existing["members"] = sorted(set(existing["members"]) | {entry["member"]})
    return result


def compare_reports(baseline: Dict[str, Any], candidate: Dict[str, Any]) -> Dict[str, Any]:
    """Compare baseline and candidate symbol dependency inventories."""
    warnings: List[str] = []
    b_art = baseline["artifact"]
    c_art = candidate["artifact"]
    if b_art["type"] != c_art["type"]:
        warnings.append(
            f"Artifact type mismatch: baseline is '{b_art['type']}', candidate is '{c_art['type']}'"
        )
    if b_art.get("architecture") != c_art.get("architecture"):
        warnings.append(
            f"Architecture mismatch: baseline is '{b_art.get('architecture')}', "
            f"candidate is '{c_art.get('architecture')}'"
        )

    b_map = _symbol_map(baseline)
    c_map = _symbol_map(candidate)

    b_names = set(b_map.keys())
    c_names = set(c_map.keys())

    added = [c_map[n] for n in sorted(c_names - b_names)]
    removed = [b_map[n] for n in sorted(b_names - c_names)]
    persistent = [c_map[n] for n in sorted(b_names & c_names)]

    strength_changes: List[Dict[str, Any]] = []
    category_changes: List[Dict[str, Any]] = []
    for name in sorted(b_names & c_names):
        if b_map[name]["kind"] != c_map[name]["kind"]:
            strength_changes.append({
                "name": name,
                "from_kind": b_map[name]["kind"],
                "to_kind": c_map[name]["kind"],
            })
        if b_map[name]["category"] != c_map[name]["category"]:
            category_changes.append({
                "name": name,
                "from_category": b_map[name]["category"],
                "to_category": c_map[name]["category"],
            })

    b_members = set(b_art.get("archive_members", []))
    c_members = set(c_art.get("archive_members", []))

    b_viol_keys = {(v["symbol"], v["rule"], v.get("member")) for v in baseline["policy_violations"]}
    new_violations = [
        v for v in candidate["policy_violations"]
        if (v["symbol"], v["rule"], v.get("member")) not in b_viol_keys
    ]

    return {
        "schema_version": 1,
        "baseline": b_art,
        "candidate": c_art,
        "warnings": sorted(warnings),
        "summary": {
            "baseline_undefined": baseline["summary"]["undefined_total"],
            "candidate_undefined": candidate["summary"]["undefined_total"],
            "new_undefined_count": len(added),
            "removed_undefined_count": len(removed),
            "persistent_undefined_count": len(persistent),
            "strength_changes_count": len(strength_changes),
            "category_changes_count": len(category_changes),
            "new_policy_violation_count": len(new_violations),
        },
        "new_undefined": added,
        "removed_undefined": removed,
        "persistent_undefined": persistent,
        "strength_changes": strength_changes,
        "category_changes": category_changes,
        "new_policy_violations": new_violations,
        "candidate_policy_violations": candidate["policy_violations"],
        "archive_members": {
            "added": sorted(c_members - b_members),
            "removed": sorted(b_members - c_members),
        },
    }


def format_analyze_text(report: Dict[str, Any]) -> str:
    art = report["artifact"]
    summ = report["summary"]
    lines = [
        f"Artifact: {art['path']}",
        f"Type: {art['type']} | Architecture: {art['architecture'] or 'n/a'} | Stripped: {art['stripped']}",
        f"Inspection tool: {report['inspection']['tool']}",
        f"Symbol table available: {art['symbol_table_available']}",
        (
            f"Counts: defined={summ['defined_count']}, "
            f"undefined={summ['undefined_total']} "
            f"(strong={summ['strong_undefined_count']}, weak={summ['weak_undefined_count']}), "
            f"violations={summ['policy_violation_count']}"
        ),
    ]
    if art["archive_members"]:
        lines.append(f"Archive members ({len(art['archive_members'])}): {', '.join(art['archive_members'])}")

    if report["undefined_by_category"]:
        lines.append("Undefined symbols by category:")
        for cat, items in report["undefined_by_category"].items():
            lines.append(f"  [{cat}] ({len(items)})")
            for item in items:
                member_suffix = f" (member: {item['member']})" if item.get("member") else ""
                lines.append(f"    - {item['name']} [{item['kind']} / {item['nm_type']}]{member_suffix}")
    else:
        lines.append("Undefined symbols: none")

    if report["policy_violations"]:
        lines.append("Policy violations:")
        for v in report["policy_violations"]:
            lines.append(f"  ! {v['symbol']} ({v['kind']}): {v['reason']} [rule: {v['rule']}]")

    if report["limitations"]:
        lines.append("Limitations / Notes:")
        for note in report["limitations"]:
            lines.append(f"  * {note}")
    return "\n".join(lines)


def format_compare_text(diff: Dict[str, Any]) -> str:
    summ = diff["summary"]
    lines = [
        f"Baseline:  {diff['baseline']['path']} ({diff['baseline']['type']}, {diff['baseline'].get('architecture') or 'n/a'})",
        f"Candidate: {diff['candidate']['path']} ({diff['candidate']['type']}, {diff['candidate'].get('architecture') or 'n/a'})",
    ]
    for w in diff["warnings"]:
        lines.append(f"WARNING: {w}")
    lines.append(
        f"Summary: baseline={summ['baseline_undefined']}, candidate={summ['candidate_undefined']}, "
        f"new={summ['new_undefined_count']}, removed={summ['removed_undefined_count']}, "
        f"persistent={summ['persistent_undefined_count']}, new_violations={summ['new_policy_violation_count']}"
    )
    if diff["new_undefined"]:
        lines.append("Newly introduced undefined symbols:")
        for item in diff["new_undefined"]:
            lines.append(f"  + {item['name']} [{item['kind']} / {item['category']}]")
    if diff["removed_undefined"]:
        lines.append("Removed undefined symbols:")
        for item in diff["removed_undefined"]:
            lines.append(f"  - {item['name']} [{item['kind']} / {item['category']}]")
    if diff["strength_changes"]:
        lines.append("Strength changes:")
        for ch in diff["strength_changes"]:
            lines.append(f"  ~ {ch['name']}: {ch['from_kind']} -> {ch['to_kind']}")
    if diff["archive_members"]["added"] or diff["archive_members"]["removed"]:
        lines.append(
            f"Archive members: added={diff['archive_members']['added']}, "
            f"removed={diff['archive_members']['removed']}"
        )
    if diff["new_policy_violations"]:
        lines.append("New policy violations:")
        for v in diff["new_policy_violations"]:
            lines.append(f"  ! {v['symbol']}: {v['reason']} [rule: {v['rule']}]")
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--format", choices=("text", "json"), default="text", help="Output format")
    common.add_argument("--nm", default=None, help="Explicit path to nm / llvm-nm tool")
    common.add_argument("--allow", action="append", default=[], help="Allow symbol name or pattern (glob or re:...)")
    common.add_argument("--deny", action="append", default=[], help="Deny symbol name or pattern (takes precedence)")
    common.add_argument("--policy", type=Path, default=None, help="Path to JSON policy file")
    common.add_argument(
        "--strict-freestanding",
        action="store_true",
        help="Disallow strong undefined symbols in final static_executable artifacts unless explicitly allowed",
    )
    common.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT_SECONDS, help="Tool timeout in seconds")

    parser = argparse.ArgumentParser(
        prog="symbol_dependencies.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_analyze = sub.add_parser("analyze", parents=[common], help="Analyze undefined symbols in an artifact")
    p_analyze.add_argument("artifact", type=Path, help="Path to ELF binary, object, shared library, or static archive")

    p_compare = sub.add_parser("compare", parents=[common], help="Compare baseline and candidate artifacts")
    p_compare.add_argument("baseline", type=Path, help="Baseline artifact path")
    p_compare.add_argument("candidate", type=Path, help="Candidate artifact path")
    p_compare.add_argument(
        "--fail-on-new-undefined",
        action="store_true",
        help="Exit with code 1 if candidate introduces any new undefined symbols",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INVALID_OR_INSUFFICIENT

    try:
        policy = load_policy(args.allow, args.deny, args.policy, args.strict_freestanding)
        if args.command == "analyze":
            report = analyze_artifact(
                args.artifact,
                policy=policy,
                explicit_nm=args.nm,
                timeout=args.timeout,
            )
            if args.format == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_analyze_text(report))
            return EXIT_POLICY_VIOLATION if report["policy_violations"] else EXIT_OK

        baseline = analyze_artifact(
            args.baseline,
            policy=policy,
            explicit_nm=args.nm,
            timeout=args.timeout,
        )
        candidate = analyze_artifact(
            args.candidate,
            policy=policy,
            explicit_nm=args.nm,
            timeout=args.timeout,
        )
        diff = compare_reports(baseline, candidate)
        if args.format == "json":
            print(json.dumps(diff, indent=2, sort_keys=True))
        else:
            print(format_compare_text(diff))

        if diff["candidate_policy_violations"]:
            return EXIT_POLICY_VIOLATION
        if args.fail_on_new_undefined and diff["summary"]["new_undefined_count"] > 0:
            return EXIT_POLICY_VIOLATION
        return EXIT_OK
    except AnalysisError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INVALID_OR_INSUFFICIENT


if __name__ == "__main__":
    raise SystemExit(main())
