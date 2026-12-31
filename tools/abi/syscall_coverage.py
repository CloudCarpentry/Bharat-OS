#!/usr/bin/env python3
"""Deterministic, source-driven syscall coverage inventory for Bharat-OS.

BH-SC-COV-001.  This tool reads the checked-in syscall dispatch tables,
number headers, integer constants, Windows personality table, Android
dispatcher, POSIX source API contract and native ABI manifest.  It never
compiles, executes or fetches anything.

Evidence policy:
  * Registration in a dispatch table or manifest is source evidence only.
  * A registered handler is not proof of complete semantics.
  * Test, build, guest execution and hardware execution evidence stay
    separate and default to NOT_RUN when no attributable evidence exists.
  * Linux compatibility coverage is never reported against an invented
    upstream denominator.  A supplied baseline is compared offline with
    its provenance attached; without one, upstream coverage is BLOCKED.
"""

from __future__ import annotations

import argparse
import bisect
import hashlib
import json
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

try:
    import yaml
except ImportError:  # pragma: no cover - exercised only on hosts without PyYAML
    yaml = None


SCHEMA_VERSION = 1
TOOL_ID = "BH-SC-COV-001"

DEFAULT_NATIVE_MANIFEST = "interface/contracts/abi/native_syscalls.json"
NATIVE_MANIFEST_ALIASES = ("interface/contracts/abi/native_syscalls.json",
                           "contracts/abi/native_syscalls.json")
LINUX_SYSCALL_SOURCE = "core/personalities/compat/linux/linux_syscall.c"
LINUX_INCLUDE_DIR = "core/personalities/abi/linux/include"
WINDOWS_SYSCALL_SOURCE = "core/personalities/compat/windows/windows_syscall.c"
WINDOWS_COMPAT_DIR = "core/personalities/compat/windows"
WINDOWS_INCLUDE_DIR = "core/personalities/abi/windows/include"
ANDROID_SYSCALL_SOURCE = "core/personalities/compat/android/android_syscall.c"
ANDROID_LINUX_TABLE_SOURCE = "core/personalities/compat/linux/linux_compat.c"
POSIX_CONTRACT = "core/lib/bharatlibc/contracts/posix_subset_v1.yaml"
POSIX_SRC_DIR = "core/lib/bharatlibc/src"
MATURITY_MANIFEST = "interface/contracts/implementation_maturity.json"
NATIVE_HANDLERS_SOURCE = "core/kernel/src/personality/native/native_syscall_handlers.c"
NATIVE_TABLE_SOURCE = "core/personalities/native/native_syscall.c"
LINUX_PROGRAMS_DOC = "docs/architecture/personalities/linux/running-linux-programs.md"
LINUX_MATRIX_DOC = "docs/architecture/personalities/linux-syscall-compat-matrix.md"
SYSCALL_PARITY_DOC = "docs/architecture/syscall/syscall-arch-parity-matrix.md"

LINUX_BUILD_FEATURE = "BHARAT_ENABLE_SUBSYS_LINUX && BHARAT_ENABLE_COMPAT_LINUX"
ANDROID_BUILD_FEATURE = "BHARAT_ENABLE_SUBSYS_ANDROID"
WINDOWS_BUILD_FEATURE = "BHARAT_ENABLE_SUBSYS_WINDOWS"

# Architecture environments used to evaluate the checked-in preprocessor
# branches.  Only constructs present in the checked-in tables are needed.
LINUX_ARCH_CONFIGS = (
    ("x86_64", {"__x86_64__": 1}, "linux-x86_64"),
    ("arm64", {"__aarch64__": 1}, "linux-arm64"),
    ("riscv64", {"__riscv": 1, "__riscv_xlen": 64}, "linux-riscv64"),
    ("arm32", {"__arm__": 1}, "linux-arm32"),
)

SUPPORTED_RAW_INTERFACES = ("native", "linux", "android", "windows")
ACTIVE_REGISTRATION_STATUSES = {
    "REGISTERED",
    "REGISTRATION_WITHOUT_HANDLER",
    "EXPLICIT_UNSUPPORTED_HANDLER",
    "EXPLICIT_FALLBACK_UNSUPPORTED",
}


class CoverageError(Exception):
    """Input or CLI error that prevents inventory generation."""

    exit_code = 2

    def __init__(self, message: str, *, path: str | None = None, line: int | None = None):
        self.path = path
        self.line = line
        location = f"{path}:{line}: " if path and line else (f"{path}: " if path else "")
        super().__init__(f"{location}{message}")


class CoverageParseError(CoverageError):
    """Source construct outside the supported pure-Python parsing subset."""

    def __init__(self, message: str, *, path: str | None = None, line: int | None = None,
                 kind: str = "unsupported_construct"):
        self.kind = kind
        super().__init__(message, path=path, line=line)


class _UnresolvedSymbol(Exception):
    def __init__(self, symbol: str):
        self.symbol = symbol
        super().__init__(symbol)


@dataclass(frozen=True)
class MacroDef:
    name: str
    expr: str
    path: str
    line: int


@dataclass
class ActiveLine:
    line_no: int
    text: str
    condition: str


@dataclass
class ActiveStream:
    path: str
    lines: list[ActiveLine] = field(default_factory=list)

    def joined(self) -> tuple[str, list[int], list[int]]:
        pieces: list[str] = []
        line_starts: list[int] = []
        line_numbers: list[int] = []
        offset = 0
        for item in self.lines:
            line_starts.append(offset)
            line_numbers.append(item.line_no)
            piece = item.text + "\n"
            pieces.append(piece)
            offset += len(piece)
        return "".join(pieces), line_starts, line_numbers

    def condition_at(self, joined: str, line_starts: list[int], line_numbers: list[int],
                     offset: int) -> str:
        if not self.lines:
            return "unconditional"
        idx = bisect.bisect_right(line_starts, max(0, offset)) - 1
        if idx < 0:
            idx = 0
        if idx >= len(self.lines):
            idx = len(self.lines) - 1
        return self.lines[idx].condition

    def line_at(self, line_starts: list[int], line_numbers: list[int],
                offset: int) -> int:
        if not self.lines:
            return 1
        idx = bisect.bisect_right(line_starts, max(0, offset)) - 1
        if idx < 0:
            idx = 0
        if idx >= len(line_numbers):
            idx = len(line_numbers) - 1
        return line_numbers[idx]


def _read_text(root: Path, rel_path: str) -> str:
    path = root / rel_path
    if not path.is_file():
        raise CoverageError("required input file is missing", path=rel_path)
    return path.read_text(encoding="utf-8", errors="replace")


def _normalize_rel(path: Path, root: Path) -> str:
    try:
        return path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return path.as_posix()


def _strip_c_comments(text: str) -> str:
    """Remove C comments while preserving newlines and string literals."""
    out: list[str] = []
    i = 0
    state = "normal"
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "normal":
            if ch == "/" and nxt == "/":
                state = "line_comment"
                out.append("  ")
                i += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block_comment"
                out.append("  ")
                i += 2
                continue
            if ch == '"':
                state = "string"
                out.append(ch)
                i += 1
                continue
            if ch == "'":
                state = "char"
                out.append(ch)
                i += 1
                continue
            out.append(ch)
            i += 1
            continue
        if state == "line_comment":
            if ch == "\n":
                state = "normal"
                out.append("\n")
            else:
                out.append(" ")
            i += 1
            continue
        if state == "block_comment":
            if ch == "*" and nxt == "/":
                state = "normal"
                out.append("  ")
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
            continue
        if state == "string":
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == '"':
                state = "normal"
            i += 1
            continue
        if state == "char":
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == "'":
                state = "normal"
            i += 1
            continue
    return "".join(out)


def _tokenize_expression(expr: str, *, path: str, line: int) -> list[tuple[str, str]]:
    tokens: list[tuple[str, str]] = []
    i = 0
    n = len(expr)
    while i < n:
        ch = expr[i]
        if ch.isspace():
            i += 1
            continue
        if ch.isdigit():
            m = re.match(r"(0[xX][0-9a-fA-F]+|0[bB][01]+|[0-9]+)([uUlL]*)", expr[i:])
            if not m:
                raise CoverageParseError(f"unsupported integer literal near '{expr[i:]}'",
                                         path=path, line=line, kind="unsupported_condition")
            tokens.append(("num", m.group(1)))
            i += len(m.group(0))
            continue
        if ch.isalpha() or ch == "_":
            m = re.match(r"[A-Za-z_][A-Za-z0-9_]*", expr[i:])
            assert m
            tokens.append(("ident", m.group(0)))
            i += len(m.group(0))
            continue
        two = expr[i:i + 2]
        if two in ("<<", ">>", "<=", ">=", "==", "!=", "&&", "||"):
            tokens.append(("op", two))
            i += 2
            continue
        if ch in "()+-*/%~!<>&^|":
            tokens.append(("op", ch))
            i += 1
            continue
        raise CoverageParseError(
            f"unsupported token '{ch}' in preprocessor/integer expression '{expr.strip()}'",
            path=path, line=line, kind="unsupported_condition")
    return tokens


class _IntExprParser:
    def __init__(self, tokens: list[tuple[str, str]], macros: dict[str, MacroDef],
                 env: dict[str, int], *, path: str, line: int, allow_defined: bool,
                 seen: tuple[str, ...] = ()):
        self.tokens = tokens
        self.pos = 0
        self.macros = macros
        self.env = env
        self.path = path
        self.line = line
        self.allow_defined = allow_defined
        self.seen = seen
        self.lenient = 0

    def parse(self) -> int:
        if not self.tokens:
            raise CoverageParseError("empty preprocessor/integer expression",
                                     path=self.path, line=self.line,
                                     kind="unsupported_condition")
        value = self._parse_or()
        if self.pos != len(self.tokens):
            tok = self.tokens[self.pos][1]
            raise CoverageParseError(f"unexpected token '{tok}' in expression",
                                     path=self.path, line=self.line,
                                     kind="unsupported_condition")
        return value

    def _peek(self) -> tuple[str, str] | None:
        if self.pos < len(self.tokens):
            return self.tokens[self.pos]
        return None

    def _accept(self, op: str) -> bool:
        tok = self._peek()
        if tok and tok == ("op", op):
            self.pos += 1
            return True
        return False

    def _parse_or(self) -> int:
        value = self._parse_and()
        while self._accept("||"):
            if value:
                self.lenient += 1
                try:
                    self._parse_and()
                finally:
                    self.lenient -= 1
                value = 1
            else:
                rhs = self._parse_and()
                value = 1 if rhs else 0
        return value

    def _parse_and(self) -> int:
        value = self._parse_bitor()
        while self._accept("&&"):
            if value:
                rhs = self._parse_bitor()
                value = 1 if rhs else 0
            else:
                self.lenient += 1
                try:
                    self._parse_bitor()
                finally:
                    self.lenient -= 1
                value = 0
        return value

    def _parse_bitor(self) -> int:
        value = self._parse_bitxor()
        while self._accept("|"):
            value |= self._parse_bitxor()
        return value

    def _parse_bitxor(self) -> int:
        value = self._parse_bitand()
        while self._accept("^"):
            value ^= self._parse_bitand()
        return value

    def _parse_bitand(self) -> int:
        value = self._parse_eq()
        while self._accept("&"):
            value &= self._parse_eq()
        return value

    def _parse_eq(self) -> int:
        value = self._parse_rel()
        while True:
            if self._accept("=="):
                value = 1 if value == self._parse_rel() else 0
            elif self._accept("!="):
                value = 1 if value != self._parse_rel() else 0
            else:
                return value

    def _parse_rel(self) -> int:
        value = self._parse_shift()
        while True:
            if self._accept("<="):
                value = 1 if value <= self._parse_shift() else 0
            elif self._accept(">="):
                value = 1 if value >= self._parse_shift() else 0
            elif self._accept("<"):
                value = 1 if value < self._parse_shift() else 0
            elif self._accept(">"):
                value = 1 if value > self._parse_shift() else 0
            else:
                return value

    def _parse_shift(self) -> int:
        value = self._parse_add()
        while True:
            if self._accept("<<"):
                value <<= self._parse_add()
            elif self._accept(">>"):
                value >>= self._parse_add()
            else:
                return value

    def _parse_add(self) -> int:
        value = self._parse_mul()
        while True:
            if self._accept("+"):
                value += self._parse_mul()
            elif self._accept("-"):
                value -= self._parse_mul()
            else:
                return value

    def _parse_mul(self) -> int:
        value = self._parse_unary()
        while True:
            if self._accept("*"):
                value *= self._parse_unary()
            elif self._accept("/"):
                rhs = self._parse_unary()
                if rhs == 0:
                    raise CoverageParseError("division by zero in expression",
                                             path=self.path, line=self.line,
                                             kind="unsupported_condition")
                value = int(value / rhs)
            elif self._accept("%"):
                rhs = self._parse_unary()
                if rhs == 0:
                    raise CoverageParseError("modulo by zero in expression",
                                             path=self.path, line=self.line,
                                             kind="unsupported_condition")
                value %= rhs
            else:
                return value

    def _parse_unary(self) -> int:
        if self._accept("!"):
            return 0 if self._parse_unary() else 1
        if self._accept("~"):
            return ~self._parse_unary()
        if self._accept("-"):
            return -self._parse_unary()
        if self._accept("+"):
            return self._parse_unary()
        return self._parse_primary()

    def _parse_primary(self) -> int:
        tok = self._peek()
        if tok is None:
            raise CoverageParseError("unexpected end of expression",
                                     path=self.path, line=self.line,
                                     kind="unsupported_condition")
        kind, text = tok
        if kind == "num":
            self.pos += 1
            return int(text, 0)
        if kind == "op" and text == "(":
            self.pos += 1
            value = self._parse_or()
            if not self._accept(")"):
                raise CoverageParseError("missing ')' in expression",
                                         path=self.path, line=self.line,
                                         kind="unsupported_condition")
            return value
        if kind == "ident":
            if self.allow_defined and text == "defined":
                self.pos += 1
                paren = self._accept("(")
                name_tok = self._peek()
                if not name_tok or name_tok[0] != "ident":
                    raise CoverageParseError("'defined' requires a macro identifier",
                                             path=self.path, line=self.line,
                                             kind="unsupported_condition")
                name = name_tok[1]
                self.pos += 1
                if paren and not self._accept(")"):
                    raise CoverageParseError("missing ')' after defined(...)",
                                             path=self.path, line=self.line,
                                             kind="unsupported_condition")
                return 1 if (name in self.macros or name in self.env) else 0
            self.pos += 1
            if text in self.env:
                return int(self.env[text])
            if text in self.macros:
                if text in self.seen:
                    raise CoverageParseError(
                        f"recursive macro alias involving '{text}'",
                        path=self.path, line=self.line, kind="unresolved_macro")
                macro = self.macros[text]
                nested_tokens = _tokenize_expression(macro.expr, path=macro.path, line=macro.line)
                parser = _IntExprParser(
                    nested_tokens, self.macros, self.env,
                    path=macro.path, line=macro.line,
                    allow_defined=self.allow_defined,
                    seen=self.seen + (text,))
                return parser.parse()
            if self.lenient:
                return 0
            if self.pos < len(self.tokens) and self.tokens[self.pos] == ("op", "("):
                raise CoverageParseError(
                    f"function-like macro call '{text}(...)' in conditional expression is unsupported",
                    path=self.path, line=self.line, kind="unsupported_condition")
            raise _UnresolvedSymbol(text)
        # Function-like invocation or stray operator.
        raise CoverageParseError(
            f"unsupported conditional/integer expression token '{text}'",
            path=self.path, line=self.line, kind="unsupported_condition")


def _resolve_int_expression(expr: str, macros: dict[str, MacroDef], env: dict[str, int], *,
                            path: str, line: int) -> int:
    tokens = _tokenize_expression(expr, path=path, line=line)
    parser = _IntExprParser(tokens, macros, env, path=path, line=line, allow_defined=False)
    return parser.parse()


def _eval_condition(expr: str, macros: dict[str, MacroDef], env: dict[str, int], *,
                    path: str, line: int) -> bool:
    tokens = _tokenize_expression(expr, path=path, line=line)
    parser = _IntExprParser(tokens, macros, env, path=path, line=line, allow_defined=True)
    return parser.parse() != 0


@dataclass
class _CondFrame:
    parent_active: bool
    active: bool
    taken: bool
    poisoned: bool
    branch_expr: str
    previous_exprs: list[str] = field(default_factory=list)
    base_expression: str = ""


class _CPreprocessorScanner:
    """Focused preprocessor over the constructs used by checked-in tables."""

    _DIRECTIVE_RE = re.compile(r"^\s*#\s*([A-Za-z_][A-Za-z0-9_]*)\b(.*)$")
    _INCLUDE_RE = re.compile(r'^\s*"([^"]+)"')

    def __init__(self, root: Path, include_dirs: Iterable[str], env: dict[str, int],
                 diagnostics: list[dict[str, Any]]):
        self.root = root
        self.include_dirs = [d.rstrip("/") for d in include_dirs]
        self.env = dict(env)
        self.macros: dict[str, MacroDef] = {}
        self.diagnostics = diagnostics
        self.visited: set[str] = set()
        self._stack: list[_CondFrame] = []

    @property
    def active(self) -> bool:
        return all(frame.active for frame in self._stack)

    def condition_expression(self) -> str:
        parts = [frame.branch_expr for frame in self._stack if frame.active and frame.branch_expr]
        return " && ".join(parts) if parts else "unconditional"

    def _record_unresolved_condition(self, rel_path: str, line_no: int, expr: str,
                                     symbol: str) -> None:
        self.diagnostics.append({
            "kind": "unresolved_conditional_expression",
            "path": rel_path,
            "line": line_no,
            "expression": expr.strip(),
            "symbol": symbol,
        })

    def _record_unresolved_macro(self, rel_path: str, line_no: int, expr: str,
                                 symbol: str, context: str) -> None:
        self.diagnostics.append({
            "kind": "unresolved_macro",
            "path": rel_path,
            "line": line_no,
            "expression": expr.strip(),
            "symbol": symbol,
            "context": context,
        })

    def _resolve_include(self, including_rel: str, name: str) -> str | None:
        candidates: list[Path] = []
        base_dir = Path(including_rel).parent
        candidates.append(self.root / base_dir / name)
        for inc in self.include_dirs:
            candidates.append(self.root / inc / name)
        for cand in candidates:
            if cand.is_file():
                return _normalize_rel(cand, self.root)
        base = Path(name).name
        if base.startswith("linux_syscall_numbers_") or base == "nt_syscall_numbers.h":
            raise CoverageError(f"required syscall number header '{name}' is missing",
                                path=including_rel)
        return None

    def scan_file(self, rel_path: str, *, collect_lines: bool) -> ActiveStream:
        text = _read_text(self.root, rel_path)
        stripped = _strip_c_comments(text)
        physical = stripped.splitlines()
        stream = ActiveStream(path=rel_path)
        stack = self._stack
        stack.clear()
        i = 0
        while i < len(physical):
            line_no = i + 1
            raw_line = physical[i]
            # Join backslash continuations for preprocessor directives.
            directive_line = raw_line.rstrip()
            consumed = 1
            while directive_line.endswith("\\") and i + consumed < len(physical):
                directive_line = directive_line[:-1] + " " + physical[i + consumed].strip()
                consumed += 1
            m = self._DIRECTIVE_RE.match(directive_line)
            if m:
                directive = m.group(1)
                rest = m.group(2).strip()
                self._handle_directive(rel_path, line_no, directive, rest, collect_lines)
                i += consumed
                continue
            if self.active and collect_lines:
                stream.lines.append(ActiveLine(line_no=line_no, text=raw_line,
                                               condition=self.condition_expression()))
            i += 1
        if stack:
            raise CoverageParseError("unterminated preprocessor condition",
                                     path=rel_path, line=line_no)
        return stream

    def _handle_directive(self, rel_path: str, line_no: int, directive: str, rest: str,
                          collect_lines: bool) -> None:
        stack = self._stack
        if directive in ("if", "ifdef", "ifndef"):
            if directive == "if":
                expr = rest
            elif directive == "ifdef":
                expr = f"defined({rest})"
            else:
                expr = f"!defined({rest})"
            parent_active = self.active
            if not parent_active:
                stack.append(_CondFrame(False, False, True, False, expr, base_expression=expr))
                return
            if not expr:
                raise CoverageParseError("empty #if expression", path=rel_path, line=line_no)
            try:
                value = _eval_condition(expr, self.macros, self.env,
                                        path=rel_path, line=line_no)
                frame = _CondFrame(True, value, value, False, expr, [expr], base_expression=expr)
            except _UnresolvedSymbol as exc:
                self._record_unresolved_condition(rel_path, line_no, expr, exc.symbol)
                frame = _CondFrame(True, False, False, True, expr, [expr], base_expression=expr)
            stack.append(frame)
            return
        if directive == "elif":
            if not stack:
                raise CoverageParseError("#elif without #if", path=rel_path, line=line_no)
            frame = stack[-1]
            combined = " && ".join([f"!({e})" for e in frame.previous_exprs] + [f"({rest})"])
            if frame.poisoned:
                frame.active = False
                frame.branch_expr = combined
                frame.previous_exprs.append(rest)
                return
            if frame.parent_active and not frame.taken:
                if not rest:
                    raise CoverageParseError("empty #elif expression",
                                             path=rel_path, line=line_no)
                try:
                    value = _eval_condition(rest, self.macros, self.env,
                                            path=rel_path, line=line_no)
                    frame.active = value
                    frame.taken = value
                    frame.branch_expr = combined
                except _UnresolvedSymbol as exc:
                    self._record_unresolved_condition(rel_path, line_no, rest, exc.symbol)
                    frame.active = False
                    frame.poisoned = True
                    frame.branch_expr = combined
            else:
                frame.active = False
                frame.branch_expr = combined
            frame.previous_exprs.append(rest)
            return
        if directive == "else":
            if not stack:
                raise CoverageParseError("#else without #if", path=rel_path, line=line_no)
            frame = stack[-1]
            if frame.poisoned:
                frame.active = False
            else:
                frame.active = frame.parent_active and not frame.taken
            frame.taken = True
            if frame.previous_exprs:
                frame.branch_expr = " && ".join(f"!({e})" for e in frame.previous_exprs)
            else:
                frame.branch_expr = "1"
            return
        if directive == "endif":
            if not stack:
                raise CoverageParseError("#endif without #if", path=rel_path, line=line_no)
            stack.pop()
            return
        if not self.active:
            return
        if directive == "define":
            m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)(.*)$", rest)
            if not m:
                raise CoverageParseError("unsupported #define syntax",
                                         path=rel_path, line=line_no)
            name, tail = m.group(1), m.group(2)
            if tail.startswith("("):
                # Function-like macro; table generators such as WIN_SYS_ENTRY are handled
                # explicitly by the table parser.  Integer resolution never expands them.
                return
            value = tail.strip()
            if not value:
                value = "1"
            self.macros[name] = MacroDef(name=name, expr=value,
                                         path=rel_path, line=line_no)
            return
        if directive == "undef":
            self.macros.pop(rest.strip(), None)
            return
        if directive == "include":
            m = self._INCLUDE_RE.match(rest)
            if not m:
                return
            header_rel = self._resolve_include(rel_path, m.group(1))
            if header_rel and header_rel not in self.visited:
                self.visited.add(header_rel)
                saved_stack = list(self._stack)
                self._stack.clear()
                try:
                    self.scan_file(header_rel, collect_lines=False)
                finally:
                    self._stack[:] = saved_stack
            return
        if directive in ("pragma", "warning", "line"):
            return
        if directive == "error":
            raise CoverageParseError("#error encountered in active branch",
                                     path=rel_path, line=line_no)
        raise CoverageParseError(f"unsupported preprocessor directive '#{directive}'",
                                 path=rel_path, line=line_no,
                                 kind="unsupported_directive")


def _find_matching_brace(text: str, open_idx: int) -> int:
    depth = 0
    i = open_idx
    n = len(text)
    state = "normal"
    while i < n:
        ch = text[i]
        if state == "normal":
            if ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return i
        elif state == "string":
            if ch == "\\":
                i += 2
                continue
            if ch == '"':
                state = "normal"
        elif state == "char":
            if ch == "\\":
                i += 2
                continue
            if ch == "'":
                state = "normal"
        i += 1
    raise CoverageParseError("unbalanced '{' in C source", kind="unsupported_construct")


@dataclass
class _ArrayInfo:
    name: str
    bound_expr: str | None
    body: str
    body_offset: int
    stream: ActiveStream
    joined: str
    line_starts: list[int]
    line_numbers: list[int]


def _extract_arrays(stream: ActiveStream) -> tuple[dict[str, _ArrayInfo], dict[str, tuple[str, int]]]:
    joined, line_starts, line_numbers = stream.joined()
    arrays: dict[str, _ArrayInfo] = {}
    array_re = re.compile(
        r"\bstatic\s+const\s+bh_syscall_meta_t\s+([A-Za-z_][A-Za-z0-9_]*)\s*"
        r"\[([^\]]*)\]\s*=\s*\{")
    for m in array_re.finditer(joined):
        open_idx = m.end() - 1
        close_idx = _find_matching_brace(joined, open_idx)
        bound = m.group(2).strip()
        arrays[m.group(1)] = _ArrayInfo(
            name=m.group(1), bound_expr=bound if bound else None,
            body=joined[open_idx + 1:close_idx], body_offset=open_idx + 1,
            stream=stream, joined=joined, line_starts=line_starts,
            line_numbers=line_numbers)
    exports: dict[str, tuple[str, int]] = {}
    export_re = re.compile(
        r"\bconst\s+bh_personality_syscall_table_t\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*\{")
    for m in export_re.finditer(joined):
        open_idx = m.end() - 1
        close_idx = _find_matching_brace(joined, open_idx)
        body = joined[open_idx + 1:close_idx]
        table_match = re.search(r"\.table\s*=\s*([A-Za-z_][A-Za-z0-9_]*)", body)
        if table_match:
            line = stream.line_at(line_starts, line_numbers, m.start())
            exports[m.group(1)] = (table_match.group(1), line)
    return arrays, exports


def _git_revision(root: Path) -> str:
    if not (root / ".git").exists():
        return "UNKNOWN"
    try:
        result = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=str(root),
            capture_output=True, text=True, timeout=10, check=False)
    except (OSError, subprocess.SubprocessError):
        return "UNKNOWN"
    if result.returncode != 0:
        return "UNKNOWN"
    revision = result.stdout.strip()
    return revision if revision else "UNKNOWN"


def _base_evidence() -> dict[str, Any]:
    return {
        "source_evidence": "PRESENT",
        "semantic_evidence": "UNKNOWN",
        "build_evidence": "NOT_RUN",
        "execution_evidence": "NOT_RUN",
        "test_evidence": "NOT_RUN",
        "guest_execution_evidence": "NOT_RUN",
        "hardware_execution_evidence": "NOT_RUN",
    }


def _split_diagnostics(diagnostics: list[dict[str, Any]]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    unresolved_macros = sorted(
        [d for d in diagnostics if d["kind"] == "unresolved_macro"],
        key=lambda d: (d["path"], d["line"], d["symbol"], d["context"]))
    unresolved_conditions = sorted(
        [d for d in diagnostics if d["kind"] == "unresolved_conditional_expression"],
        key=lambda d: (d["path"], d["line"], d["expression"], d["symbol"]))
    return unresolved_macros, unresolved_conditions


def _line_in_text(text: str, needle: str, start: int = 0) -> int | None:
    idx = text.find(needle, start)
    if idx < 0:
        return None
    return text.count("\n", 0, idx) + 1


def _compress_ranges(numbers: list[int]) -> list[list[int]]:
    if not numbers:
        return []
    ordered = sorted(set(numbers))
    ranges: list[list[int]] = []
    start = prev = ordered[0]
    for num in ordered[1:]:
        if num == prev + 1:
            prev = num
            continue
        ranges.append([start, prev])
        start = prev = num
    ranges.append([start, prev])
    return ranges


def _missing_numbers(used: set[int], length: int) -> list[int]:
    return [n for n in range(length) if n not in used]


def extract_native(root: Path) -> dict[str, Any]:
    revision = _git_revision(root)
    manifest_rel = None
    for candidate in NATIVE_MANIFEST_ALIASES:
        if (root / candidate).is_file():
            manifest_rel = candidate
            break
    if manifest_rel is None:
        raise CoverageError("native syscall manifest is missing", path=DEFAULT_NATIVE_MANIFEST)
    manifest_text = _read_text(root, manifest_rel)
    try:
        manifest = json.loads(manifest_text)
    except json.JSONDecodeError as exc:
        raise CoverageError(f"invalid native manifest JSON: {exc}", path=manifest_rel, line=exc.lineno)
    syscalls = manifest.get("syscalls")
    if not isinstance(syscalls, list):
        raise CoverageError("native manifest 'syscalls' must be a list", path=manifest_rel)

    handler_text = _read_text(root, NATIVE_HANDLERS_SOURCE)
    table_text = _read_text(root, NATIVE_TABLE_SOURCE)
    stripped_handlers = _strip_c_comments(handler_text)
    integrity: list[dict[str, Any]] = []
    diagnostics: list[dict[str, Any]] = []

    if "native_syscall_table.inc" not in table_text:
        integrity.append({"kind": "native_table_include_missing",
                          "path": NATIVE_TABLE_SOURCE, "line": None,
                          "message": "native syscall table does not include the generated manifest table"})

    def handler_definitions(handler_name: str) -> list[dict[str, Any]]:
        pattern = re.compile(
            r"\bbh_operation_result_t\s+" + re.escape(handler_name) + r"\s*\([^)]*\)\s*\{")
        defs: list[dict[str, Any]] = []
        for m in pattern.finditer(stripped_handlers):
            open_idx = m.end() - 1
            close_idx = _find_matching_brace(stripped_handlers, open_idx)
            body = stripped_handlers[open_idx + 1:close_idx]
            line = stripped_handlers.count("\n", 0, m.start()) + 1
            compact = re.sub(r"\s+", " ", body).strip()
            direct_unsupported = bool(re.fullmatch(
                r"return\s+bh_op_result_kstatus\s*\(\s*K_ERR_UNSUPPORTED\s*\)\s*;?", compact))
            defs.append({"path": NATIVE_HANDLERS_SOURCE, "line": line,
                         "direct_unsupported": direct_unsupported})
        return defs

    records: list[dict[str, Any]] = []
    seen_numbers: dict[int, list[dict[str, Any]]] = {}
    for index, sc in enumerate(syscalls):
        if not isinstance(sc, dict):
            integrity.append({"kind": "native_manifest_entry_invalid", "path": manifest_rel,
                              "line": None, "message": f"entry {index} is not an object"})
            continue
        required = ("number", "symbol", "name", "status", "handler")
        missing = [k for k in required if k not in sc]
        if missing:
            integrity.append({"kind": "native_manifest_entry_incomplete", "path": manifest_rel,
                              "line": None,
                              "message": f"entry {index} missing {', '.join(missing)}"})
            continue
        number = sc["number"]
        symbol = sc["symbol"]
        handler = sc["handler"]
        symbol_line = _line_in_text(manifest_text, f'"symbol": "{symbol}"') or 1
        defs = handler_definitions(handler)
        if defs:
            source_refs = [{"path": manifest_rel, "line": symbol_line, "role": "manifest_entry"}]
            source_refs.extend({"path": d["path"], "line": d["line"], "role": "handler_definition"}
                               for d in defs)
            if all(d["direct_unsupported"] for d in defs):
                semantic = "EXPLICIT_UNSUPPORTED_HANDLER"
                handler_status = "FOUND_DIRECT_UNSUPPORTED_RETURN"
            else:
                semantic = "UNKNOWN"
                handler_status = "FOUND_NOT_SEMANTICALLY_QUALIFIED"
        else:
            source_refs = [{"path": manifest_rel, "line": symbol_line, "role": "manifest_entry"}]
            semantic = "UNKNOWN"
            handler_status = "HANDLER_DEFINITION_NOT_FOUND"
            integrity.append({"kind": "native_handler_definition_missing",
                              "path": manifest_rel, "line": symbol_line,
                              "message": f"handler '{handler}' for {symbol} was not found"})
        record: dict[str, Any] = {
            "record_type": "syscall",
            "interface": "native",
            "architecture": "all",
            "abi_namespace": "bharat-native-abi-v1",
            "syscall_number": number,
            "symbol": symbol,
            "name": sc.get("name"),
            "handler": handler,
            "registration_status": "MANIFEST_REGISTERED",
            "architecture_condition": "all_architectures",
            "build_feature_condition": None,
            "manifest_abi_status": sc.get("status"),
            "semantic_status": semantic,
            "capability_metadata": sc.get("capability"),
            "source_path": manifest_rel,
            "source_line": symbol_line,
            "source_references": source_refs,
            "handler_definition_status": handler_status,
            "test_references": [],
            "source_revision": revision,
        }
        record.update(_base_evidence())
        records.append(record)
        seen_numbers.setdefault(number, []).append(
            {"symbol": symbol, "handler": handler, "source_line": symbol_line})

    duplicates = []
    for number, regs in sorted(seen_numbers.items()):
        if len(regs) > 1:
            handlers = {r["handler"] for r in regs}
            duplicates.append({
                "interface": "native", "architecture": "all",
                "syscall_number": number, "registrations": regs,
                "conflicting_handlers": len(handlers) > 1,
            })
            integrity.append({"kind": "duplicate_registration", "path": manifest_rel,
                              "line": regs[0]["source_line"],
                              "message": f"native syscall number {number} is registered {len(regs)} times"})

    records.sort(key=lambda r: (r["syscall_number"], r["symbol"]))
    unresolved_macros, unresolved_conditions = _split_diagnostics(diagnostics)
    native_arch_status = {
        "interface": "native",
        "architecture": "all",
        "status": "EXTRACTED",
        "manifest": manifest_rel,
        "table": "generated from native_syscalls.json via native_syscall_table.inc",
        "registered_entries": len(records),
        "manifest_abi_status_counts": {
            "stable": sum(1 for r in records if r.get("manifest_abi_status") == "stable"),
            "experimental": sum(1 for r in records if r.get("manifest_abi_status") == "experimental"),
        },
        "build_feature_condition": None,
    }
    return {
        "records": records,
        "duplicate_registrations": duplicates,
        "integrity_issues": integrity,
        "unresolved_macros": unresolved_macros,
        "unresolved_conditional_expressions": unresolved_conditions,
        "architecture_status": [native_arch_status],
        "summary": {
            "interface": "native",
            "manifest": manifest_rel,
            "manifest_version": manifest.get("version"),
            "registered_entries": len(records),
            "stable_entries": sum(1 for r in records if r.get("manifest_abi_status") == "stable"),
            "experimental_entries": sum(1 for r in records if r.get("manifest_abi_status") == "experimental"),
            "per_architecture": [native_arch_status],
        },
    }


def _parse_linux_entry_body(entry_body: str) -> dict[str, str | None]:
    fields: dict[str, str | None] = {}
    for key in ("nr", "name", "handler", "class_id", "arg_count", "flags"):
        m = re.search(r"\." + key + r"\s*=\s*", entry_body)
        if not m:
            fields[key] = None
            continue
        if key == "name":
            nm = re.match(r'"([^"]*)"', entry_body[m.end():])
            fields[key] = nm.group(1) if nm else None
        else:
            tail = entry_body[m.end():]
            # Expressions end at a top-level comma (all checked-in expressions are simple).
            comma = tail.find(",")
            expr = tail if comma < 0 else tail[:comma]
            fields[key] = expr.strip()
    return fields


def _extract_linux_arch(root: Path, arch: str, env: dict[str, int], abi_namespace: str,
                        revision: str) -> dict[str, Any]:
    diagnostics: list[dict[str, Any]] = []
    scanner = _CPreprocessorScanner(root, [LINUX_INCLUDE_DIR], env, diagnostics)
    stream = scanner.scan_file(LINUX_SYSCALL_SOURCE, collect_lines=True)
    arrays, exports = _extract_arrays(stream)
    if "bh_linux_syscall_table" not in exports:
        raise CoverageError("Linux personality exported dispatch table not found",
                            path=LINUX_SYSCALL_SOURCE)
    table_name, export_line = exports["bh_linux_syscall_table"]
    if table_name not in arrays:
        raise CoverageError(f"Linux dispatch table '{table_name}' not found",
                            path=LINUX_SYSCALL_SOURCE, line=export_line)
    array = arrays[table_name]
    integrity: list[dict[str, Any]] = []
    records: list[dict[str, Any]] = []
    table_records: list[dict[str, Any]] = []

    entry_re = re.compile(r"\[([^\]]+)\]\s*=\s*\{")
    for m in entry_re.finditer(array.body):
        open_idx = m.end() - 1
        close_idx = _find_matching_brace(array.body, open_idx)
        entry_body = array.body[open_idx + 1:close_idx]
        entry_offset = array.body_offset + m.start()
        source_line = stream.line_at(array.line_starts, array.line_numbers, entry_offset)
        condition = stream.condition_at(array.joined, array.line_starts, array.line_numbers,
                                        entry_offset)
        index_expr = m.group(1).strip()
        try:
            number = _resolve_int_expression(index_expr, scanner.macros, env,
                                             path=LINUX_SYSCALL_SOURCE, line=source_line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(LINUX_SYSCALL_SOURCE, source_line, index_expr,
                                             exc.symbol, "linux table entry index")
            continue
        fields = _parse_linux_entry_body(entry_body)
        nr_expr = fields.get("nr")
        if nr_expr is None:
            raise CoverageParseError("syscall table entry is missing .nr",
                                     path=LINUX_SYSCALL_SOURCE, line=source_line)
        try:
            nr_value = _resolve_int_expression(nr_expr, scanner.macros, env,
                                               path=LINUX_SYSCALL_SOURCE, line=source_line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(LINUX_SYSCALL_SOURCE, source_line, nr_expr,
                                             exc.symbol, "linux table entry .nr")
            continue
        if nr_value != number:
            integrity.append({
                "kind": "entry_nr_mismatch",
                "path": LINUX_SYSCALL_SOURCE,
                "line": source_line,
                "message": f"entry index {index_expr} resolves to {number} but .nr resolves to {nr_value}",
            })
        handler = fields.get("handler")
        name = fields.get("name")
        symbol = index_expr if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", index_expr) else None
        registration_status = "REGISTERED" if handler else "REGISTRATION_WITHOUT_HANDLER"
        if not handler:
            integrity.append({
                "kind": "registration_without_handler",
                "path": LINUX_SYSCALL_SOURCE,
                "line": source_line,
                "message": f"table entry {index_expr} has no handler",
            })
        record: dict[str, Any] = {
            "record_type": "syscall",
            "interface": "linux",
            "architecture": arch,
            "abi_namespace": abi_namespace,
            "syscall_number": number,
            "symbol": symbol,
            "name": name,
            "handler": handler,
            "registration_status": registration_status,
            "architecture_condition": condition,
            "build_feature_condition": LINUX_BUILD_FEATURE,
            "manifest_abi_status": "NOT_APPLICABLE_NON_NATIVE",
            "semantic_status": "UNKNOWN",
            "capability_metadata": None,
            "source_path": LINUX_SYSCALL_SOURCE,
            "source_line": source_line,
            "source_references": [{"path": LINUX_SYSCALL_SOURCE, "line": source_line,
                                   "role": "dispatch_table_entry"}],
            "table": table_name,
            "number_expression": index_expr,
            "guest_number_aliases": [],
            "test_references": [],
            "source_revision": revision,
        }
        record.update(_base_evidence())
        records.append(record)
        table_records.append(record)

    # Duplicate active numbers in the selected table.
    by_number: dict[int, list[dict[str, Any]]] = {}
    for rec in table_records:
        by_number.setdefault(rec["syscall_number"], []).append(rec)
    duplicates: list[dict[str, Any]] = []
    for number, regs in sorted(by_number.items()):
        if len(regs) > 1:
            reg_summary = [{"symbol": r["symbol"], "handler": r["handler"],
                            "source_line": r["source_line"]} for r in regs]
            handlers = {r["handler"] for r in regs if r["handler"]}
            duplicates.append({
                "interface": "linux",
                "architecture": arch,
                "syscall_number": number,
                "registrations": reg_summary,
                "conflicting_handlers": len(handlers) > 1,
            })
            integrity.append({
                "kind": "duplicate_registration",
                "path": LINUX_SYSCALL_SOURCE,
                "line": regs[0]["source_line"],
                "message": f"linux/{arch} number {number} is registered {len(regs)} times",
            })

    # ARM32 private guest number aliases (entry_of indirection).
    private_aliases: list[dict[str, Any]] = []
    if arch == "arm32":
        func_re = re.compile(r"\blinux_arm32_entry_of\s*\([^)]*\)\s*\{")
        fm = func_re.search(array.joined)
        if fm:
            f_open = fm.end() - 1
            f_close = _find_matching_brace(array.joined, f_open)
            func_body = array.joined[f_open + 1:f_close]
            for am in re.finditer(
                    r"if\s*\(\s*number\s*==\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)\s*"
                    r"return\s+([A-Za-z_][A-Za-z0-9_]*)\s*;", func_body):
                guest_sym, entry_sym = am.group(1), am.group(2)
                try:
                    guest_num = _resolve_int_expression(guest_sym, scanner.macros, env,
                                                        path=LINUX_SYSCALL_SOURCE,
                                                        line=export_line)
                    entry_num = _resolve_int_expression(entry_sym, scanner.macros, env,
                                                        path=LINUX_SYSCALL_SOURCE,
                                                        line=export_line)
                except _UnresolvedSymbol as exc:
                    scanner._record_unresolved_macro(LINUX_SYSCALL_SOURCE, export_line,
                                                     guest_sym, exc.symbol,
                                                     "linux arm32 private alias")
                    continue
                alias = {
                    "interface": "linux",
                    "architecture": arch,
                    "guest_number": guest_num,
                    "guest_symbol": guest_sym,
                    "entry_number": entry_num,
                    "entry_symbol": entry_sym,
                }
                private_aliases.append(alias)
                for rec in table_records:
                    if rec["syscall_number"] == entry_num:
                        rec["guest_number_aliases"].append({
                            "guest_number": guest_num,
                            "guest_symbol": guest_sym,
                        })

    # Unregistered number constants from the headers relevant to this architecture.
    if arch == "x86_64":
        candidate_prefixes = ("LINUX_X86_64_SYS_",)
    elif arch in ("arm64", "riscv64"):
        candidate_prefixes = ("LINUX_GENERIC_SYS_",)
    else:
        candidate_prefixes = ("LINUX_ARM32_SYS_",)
    registered_symbols = {r["symbol"] for r in table_records if r["symbol"]}
    constants: list[dict[str, Any]] = []
    for name, macro in sorted(scanner.macros.items()):
        if not name.startswith(candidate_prefixes):
            continue
        if name in registered_symbols:
            continue
        try:
            value = _resolve_int_expression(macro.expr, scanner.macros, env,
                                            path=macro.path, line=macro.line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(macro.path, macro.line, macro.expr,
                                             exc.symbol, f"linux unregistered constant {name}")
            continue
        rec: dict[str, Any] = {
            "record_type": "constant",
            "interface": "linux",
            "architecture": arch,
            "abi_namespace": abi_namespace,
            "syscall_number": value,
            "symbol": name,
            "name": None,
            "handler": None,
            "registration_status": "UNREGISTERED_CONSTANT",
            "architecture_condition": "header_declared_not_dispatched",
            "build_feature_condition": LINUX_BUILD_FEATURE,
            "manifest_abi_status": "NOT_APPLICABLE_NON_NATIVE",
            "semantic_status": "NOT_REGISTERED_NO_HANDLER",
            "capability_metadata": None,
            "source_path": macro.path,
            "source_line": macro.line,
            "source_references": [{"path": macro.path, "line": macro.line,
                                   "role": "number_constant_declaration"}],
            "table": table_name,
            "number_expression": macro.expr,
            "guest_number_aliases": [],
            "test_references": [],
            "source_revision": revision,
        }
        rec.update(_base_evidence())
        constants.append(rec)

    # Table length and holes.
    declared_length: int | None = None
    if array.bound_expr:
        try:
            declared_length = _resolve_int_expression(array.bound_expr, scanner.macros, env,
                                                      path=LINUX_SYSCALL_SOURCE,
                                                      line=export_line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(LINUX_SYSCALL_SOURCE, export_line,
                                             array.bound_expr, exc.symbol,
                                             "linux table length")
            declared_length = None
    max_index = max((r["syscall_number"] for r in table_records), default=-1)
    effective_length = declared_length if declared_length is not None else max_index + 1
    if table_records and effective_length <= max_index:
        integrity.append({
            "kind": "table_bound_too_small",
            "path": LINUX_SYSCALL_SOURCE,
            "line": export_line,
            "message": f"declared table length {effective_length} is <= max index {max_index}",
        })
    used_numbers = {r["syscall_number"] for r in table_records}
    holes = _missing_numbers(used_numbers, max(0, effective_length))
    all_records = table_records + constants
    all_records.sort(key=lambda r: (r["syscall_number"], r["registration_status"] != "REGISTERED",
                                    r["symbol"] or "", r["source_line"]))

    unresolved_macros, unresolved_conditions = _split_diagnostics(diagnostics)
    return {
        "records": all_records,
        "duplicate_registrations": duplicates,
        "integrity_issues": integrity,
        "unresolved_macros": unresolved_macros,
        "unresolved_conditional_expressions": unresolved_conditions,
        "private_syscall_aliases": private_aliases,
        "architecture_status": {
            "interface": "linux",
            "architecture": arch,
            "status": "SUPPORTED",
            "abi_namespace": abi_namespace,
            "table": table_name,
            "table_export_line": export_line,
            "registered_entries": len(table_records),
            "registered_unique_numbers": len(used_numbers),
            "explicit_unsupported_entries": 0,
            "unregistered_constants": len(constants),
            "table_length_declared": declared_length,
            "table_length_effective": effective_length,
            "table_holes": {
                "count": len(holes),
                "ranges": _compress_ranges(holes),
            },
            "duplicate_active_registrations": len(duplicates),
            "build_feature_condition": LINUX_BUILD_FEATURE,
            "build_feature_evidence": "core/personalities/CMakeLists.txt:11",
        },
    }


def extract_linux(root: Path) -> dict[str, Any]:
    revision = _git_revision(root)
    records: list[dict[str, Any]] = []
    duplicates: list[dict[str, Any]] = []
    integrity: list[dict[str, Any]] = []
    unresolved_macros: list[dict[str, Any]] = []
    unresolved_conditions: list[dict[str, Any]] = []
    private_aliases: list[dict[str, Any]] = []
    arch_statuses: list[dict[str, Any]] = []

    for arch, env, namespace in LINUX_ARCH_CONFIGS:
        result = _extract_linux_arch(root, arch, env, namespace, revision)
        records.extend(result["records"])
        duplicates.extend(result["duplicate_registrations"])
        integrity.extend(result["integrity_issues"])
        unresolved_macros.extend(result["unresolved_macros"])
        unresolved_conditions.extend(result["unresolved_conditional_expressions"])
        private_aliases.extend(result["private_syscall_aliases"])
        arch_statuses.append(result["architecture_status"])

    # RISC-V 32 Linux guest ABI is reported from repository evidence, not guessed.
    riscv32_refs = []
    if (root / LINUX_PROGRAMS_DOC).is_file():
        line = _line_in_text(_read_text(root, LINUX_PROGRAMS_DOC),
                             "RISC-V 32 does not run Linux programs")
        riscv32_refs.append({"path": LINUX_PROGRAMS_DOC, "line": line,
                             "quote": "RISC-V 32 does not run Linux programs"})
    if (root / SYSCALL_PARITY_DOC).is_file():
        line = _line_in_text(_read_text(root, SYSCALL_PARITY_DOC), "| riscv32 | 32 |")
        riscv32_refs.append({"path": SYSCALL_PARITY_DOC, "line": line,
                             "quote": "riscv32 ... Unsupported"})
    if (root / LINUX_MATRIX_DOC).is_file():
        line = _line_in_text(_read_text(root, LINUX_MATRIX_DOC),
                             "Partial. A static program starts, prints and ends")
        riscv32_refs.append({"path": LINUX_MATRIX_DOC, "line": line,
                             "quote": "Qualified Linux guest architectures exclude RISC-V 32"})
    arch_statuses.append({
        "interface": "linux",
        "architecture": "riscv32",
        "abi_namespace": "linux-riscv32-unqualified",
        "status": "UNSUPPORTED",
        "evidence_status": "PRESENT" if riscv32_refs else "UNKNOWN",
        "registered_entries": 0,
        "reason": ("Repository documentation states that RISC-V 32 does not run Linux programs "
                   "and marks its syscall parity status Unsupported. No guest ABI records are emitted."),
        "evidence_references": riscv32_refs,
    })

    # Architecture-specific differences among the four supported Linux guest ABIs.
    name_sets: dict[str, set[str]] = {}
    for arch, _, _ in LINUX_ARCH_CONFIGS:
        name_sets[arch] = {r["name"] for r in records
                           if r["interface"] == "linux" and r["architecture"] == arch
                           and r["registration_status"] == "REGISTERED" and r["name"]}
    unique_to: dict[str, list[str]] = {}
    not_in_all: dict[str, list[str]] = {}
    for arch, names in name_sets.items():
        others_union: set[str] = set().union(*(v for k, v in name_sets.items() if k != arch)) \
            if len(name_sets) > 1 else set()
        unique_to[arch] = sorted(names - others_union)
        not_in_all[arch] = sorted(name for name in names
                                  if any(name not in name_sets[other]
                                         for other in name_sets if other != arch))
    differences = {
        "linux": {
            "supported_architectures": [a for a, _, _ in LINUX_ARCH_CONFIGS],
            "registered_name_counts": {a: len(n) for a, n in name_sets.items()},
            "unique_to_architecture": unique_to,
            "present_in_this_architecture_but_not_all_others": not_in_all,
            "all_architecture_name_sets_identical": len({frozenset(v) for v in name_sets.values()}) == 1,
        }
    }

    records.sort(key=lambda r: (r["architecture"], r["syscall_number"],
                                r["registration_status"] != "REGISTERED",
                                r["symbol"] or "", r["source_line"]))
    return {
        "records": records,
        "duplicate_registrations": duplicates,
        "integrity_issues": integrity,
        "unresolved_macros": sorted(unresolved_macros, key=lambda d: (d["path"], d["line"], d["symbol"])),
        "unresolved_conditional_expressions": sorted(
            unresolved_conditions, key=lambda d: (d["path"], d["line"], d["expression"])),
        "private_syscall_aliases": private_aliases,
        "architecture_status": arch_statuses,
        "architecture_differences": differences,
        "summary": {
            "interface": "linux",
            "registered_by_architecture": {
                s["architecture"]: s.get("registered_entries", 0) for s in arch_statuses
            },
            "per_architecture": arch_statuses,
        },
    }


def _split_top_level_args(text: str) -> list[str]:
    args: list[str] = []
    current: list[str] = []
    depth = 0
    state = "normal"
    i = 0
    while i < len(text):
        ch = text[i]
        if state == "normal":
            if ch == '"':
                state = "string"
                current.append(ch)
            elif ch == "'":
                state = "char"
                current.append(ch)
            elif ch == "(":
                depth += 1
                current.append(ch)
            elif ch == ")":
                depth -= 1
                current.append(ch)
            elif ch == "," and depth == 0:
                args.append("".join(current).strip())
                current = []
            else:
                current.append(ch)
        elif state == "string":
            current.append(ch)
            if ch == "\\" and i + 1 < len(text):
                current.append(text[i + 1])
                i += 2
                continue
            if ch == '"':
                state = "normal"
        elif state == "char":
            current.append(ch)
            if ch == "\\" and i + 1 < len(text):
                current.append(text[i + 1])
                i += 2
                continue
            if ch == "'":
                state = "normal"
        i += 1
    if current or text.strip():
        args.append("".join(current).strip())
    return args


def extract_windows(root: Path) -> dict[str, Any]:
    revision = _git_revision(root)
    diagnostics: list[dict[str, Any]] = []
    env = {"__x86_64__": 1}
    scanner = _CPreprocessorScanner(root, [WINDOWS_COMPAT_DIR, WINDOWS_INCLUDE_DIR], env,
                                    diagnostics)
    stream = scanner.scan_file(WINDOWS_SYSCALL_SOURCE, collect_lines=True)
    arrays, exports = _extract_arrays(stream)
    integrity: list[dict[str, Any]] = []
    if "windows_personality_table" not in exports:
        raise CoverageError("Windows personality exported table not found",
                            path=WINDOWS_SYSCALL_SOURCE)
    table_name, export_line = exports["windows_personality_table"]
    if table_name not in arrays:
        raise CoverageError(f"Windows dispatch table '{table_name}' not found",
                            path=WINDOWS_SYSCALL_SOURCE, line=export_line)
    array = arrays[table_name]
    records: list[dict[str, Any]] = []

    for m in re.finditer(r"\bWIN_SYS_ENTRY\s*\(", array.body):
        open_paren = m.end() - 1
        depth = 0
        end = None
        i = open_paren
        while i < len(array.body):
            if array.body[i] == "(":
                depth += 1
            elif array.body[i] == ")":
                depth -= 1
                if depth == 0:
                    end = i
                    break
            i += 1
        if end is None:
            raise CoverageParseError("unterminated WIN_SYS_ENTRY invocation",
                                     path=WINDOWS_SYSCALL_SOURCE,
                                     line=stream.line_at(array.line_starts, array.line_numbers,
                                                         array.body_offset + m.start()))
        args = _split_top_level_args(array.body[open_paren + 1:end])
        entry_offset = array.body_offset + m.start()
        source_line = stream.line_at(array.line_starts, array.line_numbers, entry_offset)
        condition = stream.condition_at(array.joined, array.line_starts, array.line_numbers,
                                        entry_offset)
        if len(args) != 6:
            raise CoverageParseError("WIN_SYS_ENTRY must have exactly 6 arguments",
                                     path=WINDOWS_SYSCALL_SOURCE, line=source_line)
        id_expr, sym_literal, cls_expr, nargs_expr, flags_expr, handler = args
        name_match = re.fullmatch(r'"([^"]*)"', sym_literal)
        if not name_match:
            raise CoverageParseError("WIN_SYS_ENTRY symbol argument must be a string literal",
                                     path=WINDOWS_SYSCALL_SOURCE, line=source_line)
        try:
            number = _resolve_int_expression(id_expr, scanner.macros, env,
                                             path=WINDOWS_SYSCALL_SOURCE, line=source_line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(WINDOWS_SYSCALL_SOURCE, source_line, id_expr,
                                             exc.symbol, "windows table entry index")
            continue
        name = name_match.group(1)
        if handler == "win_sys_unsupported":
            registration_status = ("EXPLICIT_FALLBACK_UNSUPPORTED"
                                   if name == "NtUnsupported"
                                   else "EXPLICIT_UNSUPPORTED_HANDLER")
            semantic = "EXPLICIT_UNSUPPORTED_HANDLER"
            is_fallback = name == "NtUnsupported"
        else:
            registration_status = "REGISTERED"
            semantic = "UNKNOWN"
            is_fallback = False
        rec: dict[str, Any] = {
            "record_type": "syscall",
            "interface": "windows",
            "architecture": "all",
            "abi_namespace": "bharat-local-nt-abi-v1-index",
            "number_namespace": "bharat_local_nt_table_index_not_microsoft_syscall_number",
            "official_windows_syscall_number": False,
            "syscall_number": number,
            "symbol": id_expr.strip(),
            "name": name,
            "handler": handler,
            "fallback_handler": is_fallback,
            "registration_status": registration_status,
            "architecture_condition": condition,
            "build_feature_condition": WINDOWS_BUILD_FEATURE,
            "manifest_abi_status": "NOT_IN_NATIVE_MANIFEST",
            "semantic_status": semantic,
            "capability_metadata": None,
            "source_path": WINDOWS_SYSCALL_SOURCE,
            "source_line": source_line,
            "source_references": [{"path": WINDOWS_SYSCALL_SOURCE, "line": source_line,
                                   "role": "dispatch_table_entry"}],
            "table": table_name,
            "class_expression": cls_expr.strip(),
            "arg_count_expression": nargs_expr.strip(),
            "flags_expression": flags_expr.strip(),
            "guest_number_aliases": [],
            "test_references": [],
            "source_revision": revision,
        }
        rec.update(_base_evidence())
        records.append(rec)

    by_number: dict[int, list[dict[str, Any]]] = {}
    for rec in records:
        by_number.setdefault(rec["syscall_number"], []).append(rec)
    duplicates: list[dict[str, Any]] = []
    for number, regs in sorted(by_number.items()):
        if len(regs) > 1:
            duplicates.append({
                "interface": "windows", "architecture": "all", "syscall_number": number,
                "registrations": [{"symbol": r["symbol"], "handler": r["handler"],
                                   "source_line": r["source_line"]} for r in regs],
                "conflicting_handlers": len({r["handler"] for r in regs}) > 1,
            })
            integrity.append({"kind": "duplicate_registration",
                              "path": WINDOWS_SYSCALL_SOURCE,
                              "line": regs[0]["source_line"],
                              "message": f"windows number {number} is registered {len(regs)} times"})

    table_count_macro = scanner.macros.get("WIN_SYS_TABLE_COUNT")
    declared_count = None
    if table_count_macro:
        try:
            declared_count = _resolve_int_expression(table_count_macro.expr, scanner.macros, env,
                                                     path=table_count_macro.path,
                                                     line=table_count_macro.line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(table_count_macro.path, table_count_macro.line,
                                             table_count_macro.expr, exc.symbol,
                                             "WIN_SYS_TABLE_COUNT")
        if declared_count is not None and declared_count != len(records):
            integrity.append({
                "kind": "table_count_mismatch",
                "path": WINDOWS_SYSCALL_SOURCE,
                "line": export_line,
                "message": f"WIN_SYS_TABLE_COUNT={declared_count} but {len(records)} entries were parsed",
            })

    # Unregistered local NT constants.
    registered_symbols = {r["symbol"] for r in records}
    constants: list[dict[str, Any]] = []
    for name, macro in sorted(scanner.macros.items()):
        if not name.startswith("WIN_SYS_NT_"):
            continue
        if name in registered_symbols:
            continue
        try:
            value = _resolve_int_expression(macro.expr, scanner.macros, env,
                                            path=macro.path, line=macro.line)
        except _UnresolvedSymbol as exc:
            scanner._record_unresolved_macro(macro.path, macro.line, macro.expr,
                                             exc.symbol, f"windows unregistered constant {name}")
            continue
        rec = {
            "record_type": "constant",
            "interface": "windows",
            "architecture": "all",
            "abi_namespace": "bharat-local-nt-abi-v1-index",
            "number_namespace": "bharat_local_nt_table_index_not_microsoft_syscall_number",
            "official_windows_syscall_number": False,
            "syscall_number": value,
            "symbol": name,
            "name": None,
            "handler": None,
            "fallback_handler": False,
            "registration_status": "UNREGISTERED_CONSTANT",
            "architecture_condition": "header_declared_not_dispatched",
            "build_feature_condition": WINDOWS_BUILD_FEATURE,
            "manifest_abi_status": "NOT_IN_NATIVE_MANIFEST",
            "semantic_status": "NOT_REGISTERED_NO_HANDLER",
            "capability_metadata": None,
            "source_path": macro.path,
            "source_line": macro.line,
            "source_references": [{"path": macro.path, "line": macro.line,
                                   "role": "number_constant_declaration"}],
            "table": table_name,
            "guest_number_aliases": [],
            "test_references": [],
            "source_revision": revision,
        }
        rec.update(_base_evidence())
        constants.append(rec)

    all_records = sorted(records + constants,
                         key=lambda r: (r["syscall_number"],
                                        r["registration_status"] != "REGISTERED",
                                        r["symbol"] or ""))
    active_records = [r for r in records]
    named_registered = [r for r in active_records
                        if r["registration_status"] == "REGISTERED"]
    unsupported = [r for r in active_records
                   if r["registration_status"] in ("EXPLICIT_UNSUPPORTED_HANDLER",
                                                   "EXPLICIT_FALLBACK_UNSUPPORTED")]
    unresolved_macros, unresolved_conditions = _split_diagnostics(diagnostics)
    arch_status = {
        "interface": "windows",
        "architecture": "all",
        "status": "EXTRACTED",
        "abi_namespace": "bharat-local-nt-abi-v1-index",
        "table": table_name,
        "table_export_line": export_line,
        "total_entries": len(active_records),
        "registered_entries": len(named_registered),
        "explicit_unsupported_or_fallback_entries": len(unsupported),
        "unregistered_constants": len(constants),
        "declared_table_count": declared_count,
        "build_feature_condition": WINDOWS_BUILD_FEATURE,
        "build_feature_evidence": "core/personalities/CMakeLists.txt:15",
        "number_namespace_note": ("These are Bharat-OS local Windows personality table indices. "
                                  "They are not official Microsoft Windows syscall numbers."),
    }
    return {
        "records": all_records,
        "duplicate_registrations": duplicates,
        "integrity_issues": integrity,
        "unresolved_macros": unresolved_macros,
        "unresolved_conditional_expressions": unresolved_conditions,
        "architecture_status": [arch_status],
        "summary": {
            "interface": "windows",
            "total_entries": len(active_records),
            "named_registered_entries": len(named_registered),
            "explicit_unsupported_or_fallback_entries": len(unsupported),
            "unregistered_constants": len(constants),
            "per_architecture": [arch_status],
        },
    }


def extract_android(root: Path) -> dict[str, Any]:
    android_text = _read_text(root, ANDROID_SYSCALL_SOURCE)
    linux_compat_text = _read_text(root, ANDROID_LINUX_TABLE_SOURCE)
    android_stripped = _strip_c_comments(android_text)
    m = re.search(r"personality_android_get_table\s*\([^)]*\)\s*\{([^}]*)\}", android_stripped,
                  re.S)
    if not m:
        raise CoverageError("personality_android_get_table definition not found",
                            path=ANDROID_SYSCALL_SOURCE)
    body = m.group(1)
    shares_linux = bool(re.search(r"return\s+personality_linux_get_table\s*\(\s*\)\s*;", body))
    if not shares_linux:
        raise CoverageParseError(
            "Android dispatcher does not reuse personality_linux_get_table(); "
            "this source shape is outside the supported extraction subset",
            path=ANDROID_SYSCALL_SOURCE,
            line=android_stripped.count("\n", 0, m.start()) + 1,
            kind="unsupported_android_dispatcher")
    if not re.search(r"personality_linux_get_table\s*\([^)]*\)\s*\{[^}]*"
                     r"return\s+&\s*bh_linux_syscall_table\s*;", _strip_c_comments(linux_compat_text),
                     re.S):
        raise CoverageParseError(
            "personality_linux_get_table() does not return &bh_linux_syscall_table",
            path=ANDROID_LINUX_TABLE_SOURCE, kind="unsupported_linux_dispatcher")
    android_line = android_stripped.count("\n", 0, m.start()) + 1

    maturity_readiness: dict[str, Any] = {
        "status": "UNKNOWN",
        "source": MATURITY_MANIFEST,
        "evidence_references": [],
    }
    binder_readiness: dict[str, Any] = {
        "status": "UNKNOWN",
        "source": MATURITY_MANIFEST,
        "static_observation": "UNKNOWN",
        "evidence_references": [],
    }
    if (root / MATURITY_MANIFEST).is_file():
        try:
            maturity = json.loads(_read_text(root, MATURITY_MANIFEST))
            impls = {item.get("id"): item for item in maturity.get("implementations", [])
                     if isinstance(item, dict)}
            android_impl = impls.get("personality.android_compat")
            if android_impl:
                maturity_readiness = {
                    "status": android_impl.get("maturity", "UNKNOWN"),
                    "source": MATURITY_MANIFEST,
                    "evidence": android_impl.get("evidence"),
                    "evidence_references": [{"path": MATURITY_MANIFEST, "line": None,
                                             "role": "coarse_subsystem_maturity_only"}],
                    "note": "Coarse subsystem maturity; not per-syscall runtime coverage.",
                }
                binder_readiness = {
                    "status": android_impl.get("maturity", "UNKNOWN"),
                    "source": MATURITY_MANIFEST,
                    "static_observation": "UNKNOWN",
                    "evidence": android_impl.get("evidence"),
                    "evidence_references": [{"path": MATURITY_MANIFEST, "line": None,
                                             "role": "coarse_subsystem_maturity_only"}],
                    "note": ("Separate from Android runtime readiness. Binder ioctl commands are "
                             "not counted as raw Linux syscalls."),
                }
        except (json.JSONDecodeError, OSError):
            pass
    linux_text = _read_text(root, LINUX_SYSCALL_SOURCE)
    binder_line = _line_in_text(linux_text, "BINDER_WRITE_READ")
    if binder_line is not None:
        binder_readiness["static_observation"] = "BINDER_WRITE_READ_IOCTL_HANDLER_PRESENT"
        binder_readiness["evidence_references"].append(
            {"path": LINUX_SYSCALL_SOURCE, "line": binder_line,
             "role": "linux_ioctl_binder_command_constant"})

    shared_dispatcher = {
        "interface": "android",
        "abi_namespace": "linux-shared",
        "dispatcher": "personality_android_get_table",
        "delegates_to": "personality_linux_get_table",
        "linux_table": "bh_linux_syscall_table",
        "reuses_linux_registrations": True,
        "duplicate_linux_registrations_created": False,
        "counted_as_separate_raw_syscall_registrations": False,
        "build_feature_condition": ANDROID_BUILD_FEATURE,
        "source_path": ANDROID_SYSCALL_SOURCE,
        "source_line": android_line,
        "architecture_conditions": "same Linux table selection as the guest architecture",
    }
    arch_status = {
        "interface": "android",
        "architecture": "shared-linux-abi",
        "abi_namespace": "linux-shared",
        "status": "SHARED_LINUX_DISPATCH",
        "registered_entries": 0,
        "registered_entries_note": ("No separate raw syscall registrations. Android dispatcher "
                                    "returns the Linux personality table."),
        "android_runtime_readiness": maturity_readiness,
        "binder_runtime_readiness": binder_readiness,
        "build_feature_condition": ANDROID_BUILD_FEATURE,
    }
    return {
        "records": [],
        "duplicate_registrations": [],
        "integrity_issues": [],
        "unresolved_macros": [],
        "unresolved_conditional_expressions": [],
        "shared_dispatchers": [shared_dispatcher],
        "android_readiness": {
            "android_runtime_readiness": maturity_readiness,
            "binder_runtime_readiness": binder_readiness,
        },
        "architecture_status": [arch_status],
        "summary": {
            "interface": "android",
            "shared_linux_dispatcher": True,
            "duplicate_linux_registrations_created": False,
            "raw_syscall_registration_count": 0,
            "per_architecture": [arch_status],
        },
    }


def _find_function_definition(root: Path, src_dir: str, function_name: str) -> dict[str, Any] | None:
    """Locate a simple C function definition for POSIX backend source evidence."""
    if not function_name or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", function_name):
        return None
    pattern = re.compile(
        r"(?m)^[A-Za-z_][A-Za-z0-9_ \t\*]*\b" + re.escape(function_name) + r"\s*\([^;{]*\)\s*\{")
    base = root / src_dir
    if not base.is_dir():
        return None
    for path in sorted(base.rglob("*.c")):
        text = _strip_c_comments(path.read_text(encoding="utf-8", errors="replace"))
        m = pattern.search(text)
        if m:
            rel = _normalize_rel(path, root)
            line = text.count("\n", 0, m.start()) + 1
            return {"path": rel, "line": line}
    return None


def extract_posix(root: Path) -> dict[str, Any]:
    revision = _git_revision(root)
    if yaml is None:
        raise CoverageError("PyYAML is required to parse the POSIX source API contract",
                            path=POSIX_CONTRACT)
    contract_text = _read_text(root, POSIX_CONTRACT)
    try:
        data = yaml.safe_load(contract_text)
    except yaml.YAMLError as exc:
        raise CoverageError(f"invalid POSIX contract YAML: {exc}", path=POSIX_CONTRACT)
    if not isinstance(data, dict) or not isinstance(data.get("posix_subset"), dict):
        raise CoverageError("POSIX contract must contain 'posix_subset' mapping",
                            path=POSIX_CONTRACT)
    contract = data["posix_subset"]
    integrity: list[dict[str, Any]] = []
    if contract.get("kind") != "source_api_portability_layer":
        integrity.append({"kind": "posix_contract_kind_unexpected", "path": POSIX_CONTRACT,
                          "line": None,
                          "message": f"unexpected kind '{contract.get('kind')}'"})
    if contract.get("raw_kernel_syscall_namespace") is not False:
        integrity.append({"kind": "posix_contract_raw_syscall_namespace_claim",
                          "path": POSIX_CONTRACT, "line": None,
                          "message": "raw_kernel_syscall_namespace must be false"})
    functions_raw = contract.get("functions") or []
    implemented_raw = contract.get("implemented") or []
    stages_raw = contract.get("stages") or []
    if not isinstance(functions_raw, list) or not isinstance(implemented_raw, list):
        raise CoverageError("POSIX functions/implemented must be lists", path=POSIX_CONTRACT)
    functions = [str(f) for f in functions_raw]
    implemented = {str(f) for f in implemented_raw}
    stage_of: dict[str, dict[str, Any]] = {}
    stage_summaries: list[dict[str, Any]] = []
    for stage in stages_raw:
        if not isinstance(stage, dict):
            continue
        stage_num = stage.get("stage")
        stage_functions = [str(f) for f in (stage.get("functions") or [])]
        info = {
            "stage": stage_num,
            "name": stage.get("name"),
            "prerequisite": stage.get("prerequisite"),
            "function_count": len(stage_functions),
            "functions": sorted(stage_functions),
        }
        stage_summaries.append(info)
        for fn in stage_functions:
            stage_of[fn] = info
    unknown_implemented = sorted(implemented - set(functions))
    if unknown_implemented:
        integrity.append({"kind": "posix_implemented_not_in_functions",
                          "path": POSIX_CONTRACT, "line": None,
                          "message": f"implemented entries not in functions: {unknown_implemented}"})
    function_lines: dict[str, int] = {}
    yaml_lines = contract_text.splitlines()
    section: str | None = None
    for idx, yaml_line in enumerate(yaml_lines, start=1):
        if yaml_line.startswith("  ") and not yaml_line.startswith("    "):
            key_match = re.match(r"^  ([A-Za-z_][A-Za-z0-9_]*):", yaml_line)
            if key_match:
                section = key_match.group(1)
                continue
            item_match = re.match(r"^  -\s+([^\s#]+)\s*$", yaml_line)
            if item_match and section == "functions":
                function_lines.setdefault(item_match.group(1), idx)

    contract_test = "core/lib/bharatlibc/tests/contracts/test_posix_subset_contract.py"
    records: list[dict[str, Any]] = []
    for fn in functions:
        stage = stage_of.get(fn)
        if fn in implemented:
            contract_status = "CONTRACT_IMPLEMENTED_CLAIM"
        elif stage is not None:
            contract_status = "CONTRACT_PLANNED"
        else:
            contract_status = "CONTRACT_UNSUPPORTED_OR_UNDECLARED"
        backend = _find_function_definition(root, POSIX_SRC_DIR, fn)
        backend_evidence = "PRESENT" if backend else "NOT_FOUND"
        source_refs = [{"path": POSIX_CONTRACT,
                        "line": function_lines.get(fn),
                        "role": "source_api_contract_declaration"}]
        if backend:
            source_refs.append({"path": backend["path"], "line": backend["line"],
                                "role": "backend_symbol_definition"})
        rec: dict[str, Any] = {
            "record_type": "source_api",
            "interface": "posix",
            "architecture": "source",
            "abi_namespace": "bharatlibc-posix-source-api-v1",
            "source_api": fn,
            "syscall_number": None,
            "symbol": fn,
            "name": fn,
            "handler": None,
            "registration_status": contract_status,
            "architecture_condition": "source_api_portability_layer",
            "build_feature_condition": None,
            "manifest_abi_status": "NOT_A_RAW_SYSCALL",
            "semantic_status": "UNKNOWN",
            "capability_metadata": None,
            "source_path": POSIX_CONTRACT,
            "source_line": function_lines.get(fn),
            "source_references": source_refs,
            "is_raw_syscall": False,
            "counted_as_raw_syscall": False,
            "contract_stage": stage["stage"] if stage else None,
            "contract_stage_name": stage["name"] if stage else None,
            "contract_stage_prerequisite": stage.get("prerequisite") if stage else None,
            "backend_source_evidence": backend_evidence,
            "test_references": ([{"path": contract_test, "role": "contract_structure_test"}]
                                if (root / contract_test).is_file() else []),
            "source_revision": revision,
        }
        rec.update(_base_evidence())
        # Contract structure test is attributable to the source contract file, not to per-API
        # runtime semantics.  Keep execution/test evidence as NOT_RUN for honesty.
        if rec["test_references"]:
            rec["test_evidence"] = "NOT_RUN"
        records.append(rec)

    arch_status = {
        "interface": "posix",
        "architecture": "source",
        "abi_namespace": "bharatlibc-posix-source-api-v1",
        "status": "SOURCE_API_CONTRACT_ONLY",
        "raw_kernel_syscall_namespace": False,
        "counted_as_raw_syscalls": False,
        "source_api_count": len(functions),
        "contract_implemented_claim_count": len([r for r in records
                                                 if r["registration_status"] == "CONTRACT_IMPLEMENTED_CLAIM"]),
        "contract_planned_count": len([r for r in records
                                       if r["registration_status"] == "CONTRACT_PLANNED"]),
        "unsupported_or_undeclared_count": len([r for r in records
                                                if r["registration_status"] ==
                                                "CONTRACT_UNSUPPORTED_OR_UNDECLARED"]),
        "backend_source_present_count": len([r for r in records
                                             if r["backend_source_evidence"] == "PRESENT"]),
        "backend_source_not_found_count": len([r for r in records
                                               if r["backend_source_evidence"] == "NOT_FOUND"]),
    }
    return {
        "records": sorted(records, key=lambda r: r["source_api"]),
        "duplicate_registrations": [],
        "integrity_issues": integrity,
        "unresolved_macros": [],
        "unresolved_conditional_expressions": [],
        "posix_summary": {
            "interface": "posix",
            "kind": contract.get("kind"),
            "raw_kernel_syscall_namespace": contract.get("raw_kernel_syscall_namespace"),
            "translation_path": contract.get("translation_path"),
            "stages": stage_summaries,
            "implemented_contract_claims": sorted(implemented),
            "counted_as_raw_syscalls": False,
            "test_references": ([{"path": contract_test, "role": "contract_structure_test"}]
                                if (root / contract_test).is_file() else []),
            "per_architecture": [arch_status],
        },
        "architecture_status": [arch_status],
        "summary": {
            "interface": "posix",
            "source_api_count": len(functions),
            "implemented_contract_claim_count": arch_status["contract_implemented_claim_count"],
            "planned_count": arch_status["contract_planned_count"],
            "backend_source_present_count": arch_status["backend_source_present_count"],
            "counted_as_raw_syscalls": False,
            "per_architecture": [arch_status],
        },
    }


def _source_inputs(root: Path) -> list[dict[str, Any]]:
    candidates = [
        DEFAULT_NATIVE_MANIFEST,
        "contracts/abi/native_syscalls.json",
        LINUX_SYSCALL_SOURCE,
        f"{LINUX_INCLUDE_DIR}/linux_syscall_numbers_x86_64.h",
        f"{LINUX_INCLUDE_DIR}/linux_syscall_numbers_generic.h",
        f"{LINUX_INCLUDE_DIR}/linux_syscall_numbers_arm32.h",
        WINDOWS_SYSCALL_SOURCE,
        f"{WINDOWS_COMPAT_DIR}/windows_internal.h",
        f"{WINDOWS_INCLUDE_DIR}/nt_syscall_numbers.h",
        ANDROID_SYSCALL_SOURCE,
        ANDROID_LINUX_TABLE_SOURCE,
        POSIX_CONTRACT,
        MATURITY_MANIFEST,
        NATIVE_TABLE_SOURCE,
        NATIVE_HANDLERS_SOURCE,
        LINUX_PROGRAMS_DOC,
        LINUX_MATRIX_DOC,
        SYSCALL_PARITY_DOC,
    ]
    inputs: list[dict[str, Any]] = []
    for rel in sorted(set(candidates)):
        path = root / rel
        if not path.is_file():
            continue
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        inputs.append({"path": rel, "sha256": digest})
    return inputs


def _load_linux_uapi_baseline(root: Path, baseline_arg: str | None,
                              linux_records: list[dict[str, Any]]) -> dict[str, Any]:
    if not baseline_arg:
        return {
            "status": "BLOCKED",
            "reason": ("No pinned upstream Linux UAPI baseline was supplied. "
                       "No Linux compatibility percentage is computed against an invented denominator."),
            "supplied": False,
            "coverage": {},
        }
    baseline_path = Path(baseline_arg)
    if not baseline_path.is_absolute():
        baseline_path = (Path.cwd() / baseline_path).resolve()
        if not baseline_path.is_file():
            baseline_path = (root / baseline_arg).resolve()
    if not baseline_path.is_file():
        raise CoverageError("Linux UAPI baseline file is missing", path=baseline_arg)
    try:
        data = json.loads(baseline_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise CoverageError(f"invalid Linux UAPI baseline JSON: {exc}", path=baseline_arg,
                            line=exc.lineno)
    provenance = data.get("provenance") if isinstance(data, dict) else None
    if not isinstance(provenance, dict) or not provenance.get("source") or not provenance.get("revision"):
        return {
            "status": "BLOCKED",
            "reason": "Supplied baseline has no provenance with source and revision; denominator not trusted.",
            "supplied": True,
            "provided_path": baseline_arg,
            "coverage": {},
        }
    arch_data = data.get("architectures") or data.get("syscalls")
    if not isinstance(arch_data, dict):
        return {
            "status": "BLOCKED",
            "reason": "Supplied baseline has no per-architecture syscall mapping.",
            "supplied": True,
            "provided_path": baseline_arg,
            "provenance": provenance,
            "coverage": {},
        }
    kind = str(provenance.get("kind", "local")).lower()
    trusted_pinned = "pinned" in kind and "upstream" in kind
    coverage: dict[str, Any] = {}
    for arch, _, _ in LINUX_ARCH_CONFIGS:
        entries = arch_data.get(arch)
        if entries is None:
            coverage[arch] = {
                "status": "BLOCKED",
                "reason": "baseline has no entries for this architecture",
                "baseline_entries": None,
                "coverage_percent": None,
            }
            continue
        baseline_names: set[str] = set()
        if isinstance(entries, dict):
            for _, name in entries.items():
                if isinstance(name, str):
                    baseline_names.add(name)
        elif isinstance(entries, list):
            for entry in entries:
                if isinstance(entry, str):
                    baseline_names.add(entry)
                elif isinstance(entry, dict) and isinstance(entry.get("name"), str):
                    baseline_names.add(entry["name"])
                elif isinstance(entry, dict) and isinstance(entry.get("symbol"), str):
                    baseline_names.add(entry["symbol"])
        else:
            coverage[arch] = {
                "status": "BLOCKED",
                "reason": "baseline architecture entry has unsupported shape",
                "baseline_entries": None,
                "coverage_percent": None,
            }
            continue
        our_names = {r["name"] for r in linux_records
                     if r["interface"] == "linux" and r["architecture"] == arch
                     and r["registration_status"] == "REGISTERED" and r["name"]}
        covered = baseline_names & our_names
        missing = sorted(baseline_names - our_names)
        extra = sorted(our_names - baseline_names)
        total = len(baseline_names)
        coverage[arch] = {
            "status": "COMPARED_TO_SUPPLIED_BASELINE",
            "baseline_entries": total,
            "covered_entries": len(covered),
            "missing_from_bharat": missing,
            "extra_in_bharat_not_in_baseline": extra,
            "coverage_percent": (round(100.0 * len(covered) / total, 2) if total else None),
        }
    return {
        "status": ("COMPARED_WITH_PINNED_UPSTREAM_BASELINE" if trusted_pinned
                   else "COMPARED_WITH_SUPPLIED_LOCAL_BASELINE"),
        "trusted_upstream_denominator": trusted_pinned,
        "provenance": provenance,
        "supplied": True,
        "provided_path": baseline_arg,
        "coverage": coverage,
    }


def build_inventory(root: Path, *, linux_uapi_baseline: str | None = None) -> dict[str, Any]:
    root = root.resolve()
    revision = _git_revision(root)
    native = extract_native(root)
    linux = extract_linux(root)
    windows = extract_windows(root)
    android = extract_android(root)
    posix = extract_posix(root)

    records: list[dict[str, Any]] = []
    duplicates: list[dict[str, Any]] = []
    integrity: list[dict[str, Any]] = []
    unresolved_macros: list[dict[str, Any]] = []
    unresolved_conditions: list[dict[str, Any]] = []
    arch_statuses: list[dict[str, Any]] = []
    per_architecture: list[dict[str, Any]] = []

    for section in (native, linux, windows, android, posix):
        records.extend(section["records"])
        duplicates.extend(section["duplicate_registrations"])
        integrity.extend(section["integrity_issues"])
        unresolved_macros.extend(section["unresolved_macros"])
        unresolved_conditions.extend(section["unresolved_conditional_expressions"])
        arch_statuses.extend(section["architecture_status"])
        per_architecture.extend(section["summary"]["per_architecture"])

    records.sort(key=lambda r: (
        r["interface"], r["architecture"], r.get("record_type", ""),
        -1 if r.get("syscall_number") is None else r["syscall_number"],
        r.get("source_api") or "", r.get("symbol") or "", r.get("registration_status", ""),
        r.get("source_line") or 0))
    duplicates.sort(key=lambda d: (
        d["interface"], d["architecture"], d["syscall_number"]))
    unresolved_macros.sort(key=lambda d: (d["path"], d["line"], d.get("symbol", "")))
    unresolved_conditions.sort(key=lambda d: (d["path"], d["line"], d.get("expression", "")))

    upstream = _load_linux_uapi_baseline(root, linux_uapi_baseline, records)

    interface_summary = {
        "native": native["summary"],
        "linux": linux["summary"],
        "android": android["summary"],
        "windows": windows["summary"],
        "posix": posix["summary"],
    }
    registered_totals_by_architecture = {}
    for entry in per_architecture:
        key = f"{entry['interface']}:{entry['architecture']}"
        if "registered_entries" in entry:
            registered_totals_by_architecture[key] = entry["registered_entries"]
        elif "source_api_count" in entry:
            registered_totals_by_architecture[key] = entry["source_api_count"]

    report: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_ID,
        "scope": {
            "deterministic": True,
            "no_build_or_emulator_execution": True,
            "records_are_source_inventory_not_runtime_qualification": True,
            "semantics_policy": ("Registered handlers do not imply fully implemented semantics. "
                                 "Coarse subsystem maturity is never expanded to per-syscall coverage."),
            "posix_not_raw_syscalls": True,
            "windows_indices_not_official_microsoft_numbers": True,
            "linux_upstream_coverage_without_baseline": "BLOCKED",
        },
        "source_revision": {"revision": revision},
        "source_inputs": _source_inputs(root),
        "summary": {
            "total_records": len(records),
            "record_type_counts": {
                "syscall": sum(1 for r in records if r["record_type"] == "syscall"),
                "constant": sum(1 for r in records if r["record_type"] == "constant"),
                "source_api": sum(1 for r in records if r["record_type"] == "source_api"),
            },
            "interfaces": interface_summary,
            "registered_totals_by_architecture": registered_totals_by_architecture,
            "duplicate_registration_count": len(duplicates),
            "unresolved_macro_count": len(unresolved_macros),
            "unresolved_conditional_expression_count": len(unresolved_conditions),
            "integrity_issue_count": len(integrity),
            "upstream_linux_baseline_status": upstream["status"],
            "evidence_status_counts": {
                field: {
                    "PRESENT": sum(1 for r in records if r.get(field) == "PRESENT"),
                    "UNKNOWN": sum(1 for r in records if r.get(field) == "UNKNOWN"),
                    "NOT_RUN": sum(1 for r in records if r.get(field) == "NOT_RUN"),
                }
                for field in ("source_evidence", "semantic_evidence", "build_evidence",
                              "execution_evidence", "test_evidence",
                              "guest_execution_evidence", "hardware_execution_evidence")
            },
        },
        "per_architecture": per_architecture,
        "architecture_status": arch_statuses,
        "architecture_differences": linux["architecture_differences"],
        "private_syscall_aliases": linux["private_syscall_aliases"],
        "shared_dispatchers": android["shared_dispatchers"],
        "android_readiness": android["android_readiness"],
        "posix_contract": posix["posix_summary"],
        "windows_namespace": {
            "abi_namespace": "bharat-local-nt-abi-v1-index",
            "official_microsoft_windows_syscall_numbers": False,
            "note": ("Local NT ABI table indices are never presented as official Microsoft "
                     "Windows syscall numbers."),
        },
        "records": records,
        "duplicate_registrations": duplicates,
        "integrity_issues": sorted(integrity, key=lambda d: (
            d["kind"], d.get("path") or "", d.get("line") or 0, d.get("message") or "")),
        "unresolved_macros": unresolved_macros,
        "unresolved_conditional_expressions": unresolved_conditions,
        "unregistered_constants": [
            {"interface": r["interface"], "architecture": r["architecture"],
             "symbol": r["symbol"], "syscall_number": r["syscall_number"],
             "source_path": r["source_path"], "source_line": r["source_line"]}
            for r in records if r["registration_status"] == "UNREGISTERED_CONSTANT"
        ],
        "upstream_linux_baseline": upstream,
    }
    return report


def _record_key(record: dict[str, Any]) -> tuple[str, str, str, str]:
    identity = record.get("source_api") or record.get("symbol") or ""
    return (record.get("interface", ""), record.get("architecture", ""),
            record.get("record_type", ""), identity)


def compare_inventories(before: dict[str, Any], after: dict[str, Any]) -> dict[str, Any]:
    if not isinstance(before, dict) or not isinstance(after, dict):
        raise CoverageError("both comparison inputs must be JSON report objects")
    before_records = before.get("records")
    after_records = after.get("records")
    if not isinstance(before_records, list) or not isinstance(after_records, list):
        raise CoverageError("comparison input is missing a 'records' list")

    before_map = {_record_key(r): r for r in before_records if isinstance(r, dict)}
    after_map = {_record_key(r): r for r in after_records if isinstance(r, dict)}
    added: list[dict[str, Any]] = []
    removed: list[dict[str, Any]] = []
    changed_number: list[dict[str, Any]] = []
    changed_handler: list[dict[str, Any]] = []
    changed_status: list[dict[str, Any]] = []
    for key in sorted(after_map.keys() - before_map.keys()):
        rec = after_map[key]
        if rec.get("registration_status") in ACTIVE_REGISTRATION_STATUSES:
            added.append({"key": list(key), "interface": rec.get("interface"),
                          "architecture": rec.get("architecture"),
                          "syscall_number": rec.get("syscall_number"),
                          "symbol": rec.get("symbol"), "handler": rec.get("handler"),
                          "registration_status": rec.get("registration_status"),
                          "source_path": rec.get("source_path"),
                          "source_line": rec.get("source_line")})
    for key in sorted(before_map.keys() - after_map.keys()):
        rec = before_map[key]
        if rec.get("registration_status") in ACTIVE_REGISTRATION_STATUSES:
            removed.append({"key": list(key), "interface": rec.get("interface"),
                            "architecture": rec.get("architecture"),
                            "syscall_number": rec.get("syscall_number"),
                            "symbol": rec.get("symbol"), "handler": rec.get("handler"),
                            "registration_status": rec.get("registration_status"),
                            "source_path": rec.get("source_path"),
                            "source_line": rec.get("source_line")})
    for key in sorted(before_map.keys() & after_map.keys()):
        old, new = before_map[key], after_map[key]
        if old.get("syscall_number") != new.get("syscall_number"):
            changed_number.append({"key": list(key),
                                   "before_syscall_number": old.get("syscall_number"),
                                   "after_syscall_number": new.get("syscall_number"),
                                   "symbol": new.get("symbol") or old.get("symbol")})
        if old.get("handler") != new.get("handler"):
            changed_handler.append({"key": list(key),
                                    "before_handler": old.get("handler"),
                                    "after_handler": new.get("handler"),
                                    "symbol": new.get("symbol") or old.get("symbol")})
        if old.get("registration_status") != new.get("registration_status"):
            changed_status.append({"key": list(key),
                                   "before_status": old.get("registration_status"),
                                   "after_status": new.get("registration_status"),
                                   "symbol": new.get("symbol") or old.get("symbol")})
    identical = not (added or removed or changed_number or changed_handler or changed_status)
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_ID,
        "comparison": {
            "before_source_revision": (before.get("source_revision") or {}).get("revision"),
            "after_source_revision": (after.get("source_revision") or {}).get("revision"),
            "identical": identical,
            "added_registrations": added,
            "removed_registrations": removed,
            "changed_numeric_assignments": changed_number,
            "changed_handlers": changed_handler,
            "changed_statuses": changed_status,
            "summary": {
                "added_registrations": len(added),
                "removed_registrations": len(removed),
                "changed_numeric_assignments": len(changed_number),
                "changed_handlers": len(changed_handler),
                "changed_statuses": len(changed_status),
            },
        },
        "classification": {
            "differences_are_reported_not_automatically_abi_violations": True,
            "native_abi_lock_enforcement": ("Use 'python3 tools/abi/syscall_abi.py --check' "
                                            "for official native ABI lock enforcement."),
            "note": ("A changed or missing registration is reported for review. It is only an "
                     "ABI violation when the existing native ABI lock or another existing "
                     "contract establishes that requirement."),
        },
    }


def _render_markdown_report(report: dict[str, Any]) -> str:
    lines: list[str] = []
    lines.append("# Bharat-OS Syscall Coverage Inventory")
    lines.append("")
    lines.append(f"Tool: `{report['tool']}`  ")
    lines.append(f"Source revision: `{report['source_revision']['revision']}`")
    lines.append("")
    lines.append("This is source-driven inventory evidence. Registered handlers are not proof "
                 "of complete semantics, and no build, guest execution or hardware execution "
                 "evidence is implied.")
    lines.append("")
    summary = report["summary"]
    lines.append("## Summary")
    lines.append("")
    lines.append("| Interface | Architecture | Registered entries | Notes |")
    lines.append("|---|---|---:|---|")
    for entry in report["per_architecture"]:
        if entry["interface"] == "native":
            count = entry.get("registered_entries", 0)
            note = "Manifest entries; ABI status is interface stability, not runtime proof"
        elif entry["interface"] == "linux":
            count = entry.get("registered_entries", 0)
            if entry.get("status") == "UNSUPPORTED":
                note = "RISC-V 32 guest ABI unsupported per repository evidence"
            else:
                note = (f"table `{entry.get('table')}`; holes {entry['table_holes']['count']}; "
                        f"unregistered constants {entry.get('unregistered_constants', 0)}")
        elif entry["interface"] == "android":
            count = 0
            note = "Reuses shared Linux dispatcher; no duplicate registrations"
        elif entry["interface"] == "windows":
            count = entry.get("total_entries", 0)
            note = (f"local NT indices; {entry.get('registered_entries', 0)} registered + "
                    f"{entry.get('explicit_unsupported_or_fallback_entries', 0)} explicit "
                    "unsupported/fallback")
        else:
            count = entry.get("source_api_count", 0)
            note = "POSIX source APIs, not raw syscalls"
        lines.append(f"| {entry['interface']} | {entry['architecture']} | {count} | {note} |")
    lines.append("")
    if report.get("upstream_linux_baseline", {}).get("status") == "BLOCKED":
        lines.append("## Upstream Linux Baseline")
        lines.append("")
        lines.append("Status: **BLOCKED** — " + report["upstream_linux_baseline"]["reason"])
        lines.append("")
    unresolved_macros = report.get("unresolved_macros", [])
    unresolved_conditions = report.get("unresolved_conditional_expressions", [])
    if unresolved_macros or unresolved_conditions or report.get("integrity_issues"):
        lines.append("## Parse and Integrity Issues")
        lines.append("")
        for item in unresolved_macros:
            lines.append(f"- Unresolved macro `{item['symbol']}` at `{item['path']}:{item['line']}` "
                         f"({item['context']}, expression `{item['expression']}`)")
        for item in unresolved_conditions:
            lines.append(f"- Unresolved conditional expression `{item['expression']}` at "
                         f"`{item['path']}:{item['line']}` (symbol `{item['symbol']}`)")
        for item in report.get("integrity_issues", []):
            lines.append(f"- Integrity `{item['kind']}` at `{item.get('path')}:{item.get('line')}`: "
                         f"{item['message']}")
        lines.append("")
    else:
        lines.append("## Parse and Integrity Issues")
        lines.append("")
        lines.append("None. No unresolved macros, unresolved conditions or duplicate active "
                     "registrations were found.")
        lines.append("")

    lines.append("## Architecture-specific Linux Differences")
    lines.append("")
    linux_diff = report.get("architecture_differences", {}).get("linux", {})
    lines.append("Registered syscall names by architecture: " +
                 ", ".join(f"`{k}`={v}" for k, v in
                           linux_diff.get("registered_name_counts", {}).items()))
    lines.append("")
    for arch, names in linux_diff.get("unique_to_architecture", {}).items():
        lines.append(f"- Unique to `{arch}`: " + (", ".join(f"`{n}`" for n in names) if names else "none"))
    lines.append("")
    if report.get("private_syscall_aliases"):
        lines.append("### ARM32 Private Guest Number Aliases")
        lines.append("")
        for alias in report["private_syscall_aliases"]:
            lines.append(f"- `{alias['guest_symbol']}` = {alias['guest_number']} -> entry "
                         f"`{alias['entry_symbol']}` = {alias['entry_number']}")
        lines.append("")
    lines.append("## Windows Local NT ABI Namespace")
    lines.append("")
    lines.append(report["windows_namespace"]["note"])
    lines.append("")
    lines.append("## Android Shared Dispatcher and Readiness")
    lines.append("")
    for dispatcher in report.get("shared_dispatchers", []):
        lines.append(f"- `{dispatcher['dispatcher']}()` -> `{dispatcher['delegates_to']}()`; "
                     "shared Linux registrations are not duplicated.")
    readiness = report.get("android_readiness", {})
    lines.append(f"- Android runtime readiness (coarse): "
                 f"`{readiness.get('android_runtime_readiness', {}).get('status', 'UNKNOWN')}`")
    lines.append(f"- Binder runtime readiness (separate, coarse): "
                 f"`{readiness.get('binder_runtime_readiness', {}).get('status', 'UNKNOWN')}`")
    lines.append("")
    lines.append("## POSIX Source API Contract")
    lines.append("")
    posix = report.get("posix_contract", {})
    lines.append("POSIX entries are source API contract claims, not raw syscalls. "
                 f"Implemented claims: {posix.get('implemented_contract_claims')}")
    lines.append("")

    lines.append("## Complete Registration Inventory")
    lines.append("")
    for interface in ("native", "linux", "windows", "android", "posix"):
        interface_records = [r for r in report["records"] if r["interface"] == interface]
        if not interface_records:
            continue
        lines.append(f"### {interface}")
        lines.append("")
        if interface == "posix":
            lines.append("| API | Architecture | Status | Backend source | Source ref |")
            lines.append("|---|---|---|---|---|")
            for r in interface_records:
                lines.append(f"| `{r['source_api']}` | {r['architecture']} | "
                             f"`{r['registration_status']}` | `{r['backend_source_evidence']}` | "
                             f"`{r['source_path']}:{r['source_line']}` |")
        else:
            lines.append("| Arch | Number | Symbol / API | Handler | Status | Condition | Source |")
            lines.append("|---|---:|---|---|---|---|---|")
            for r in interface_records:
                number = "-" if r.get("syscall_number") is None else str(r["syscall_number"])
                identity = r.get("symbol") or r.get("name") or ""
                condition = (r.get("architecture_condition") or "").replace("|", "\\|")
                handler = r.get("handler") or "-"
                lines.append(f"| {r['architecture']} | {number} | `{identity}` | `{handler}` | "
                             f"`{r['registration_status']}` | `{condition}` | "
                             f"`{r['source_path']}:{r['source_line']}` |")
        lines.append("")
    unregistered = report.get("unregistered_constants", [])
    lines.append("## Unregistered Constants")
    lines.append("")
    if not unregistered:
        lines.append("None.")
    else:
        lines.append("| Interface | Arch | Number | Symbol | Source |")
        lines.append("|---|---|---:|---|---|")
        for item in unregistered:
            lines.append(f"| {item['interface']} | {item['architecture']} | "
                         f"{item['syscall_number']} | `{item['symbol']}` | "
                         f"`{item['source_path']}:{item['source_line']}` |")
    lines.append("")
    lines.append("## Evidence Gaps")
    lines.append("")
    counts = summary["evidence_status_counts"]
    lines.append("- Semantic evidence UNKNOWN: "
                 f"{counts['semantic_evidence']['UNKNOWN']} of {summary['total_records']} records")
    lines.append("- Build evidence NOT_RUN: "
                 f"{counts['build_evidence']['NOT_RUN']} records")
    lines.append("- Test evidence NOT_RUN: "
                 f"{counts['test_evidence']['NOT_RUN']} records")
    lines.append("- Guest execution evidence NOT_RUN: "
                 f"{counts['guest_execution_evidence']['NOT_RUN']} records")
    lines.append("- Hardware execution evidence NOT_RUN: "
                 f"{counts['hardware_execution_evidence']['NOT_RUN']} records")
    lines.append("- Upstream Linux denominator coverage: "
                 f"`{summary['upstream_linux_baseline_status']}`")
    lines.append("")
    return "\n".join(lines)


def _render_markdown_compare(comparison: dict[str, Any]) -> str:
    comp = comparison["comparison"]
    lines = ["# Syscall Coverage Comparison", "",
             f"Before revision: `{comp['before_source_revision']}`  ",
             f"After revision: `{comp['after_source_revision']}`  ",
             f"Identical: `{comp['identical']}`", ""]
    for key, title in (
        ("added_registrations", "Added Registrations"),
        ("removed_registrations", "Removed Registrations"),
        ("changed_numeric_assignments", "Changed Numeric Assignments"),
        ("changed_handlers", "Changed Handlers"),
        ("changed_statuses", "Changed Registration Statuses"),
    ):
        lines.append(f"## {title}")
        lines.append("")
        items = comp[key]
        if not items:
            lines.append("None.")
        else:
            for item in items:
                lines.append(f"- `{item}`")
        lines.append("")
    lines.append("## Classification")
    lines.append("")
    lines.append(comparison["classification"]["note"])
    lines.append(comparison["classification"]["native_abi_lock_enforcement"])
    lines.append("")
    return "\n".join(lines)


def _run_native_abi_check(root: Path) -> dict[str, Any]:
    script = root / "tools/abi/syscall_abi.py"
    if not script.is_file():
        return {"command": "python3 tools/abi/syscall_abi.py --check",
                "status": "SKIPPED", "reason": "syscall_abi.py not present in repository root"}
    try:
        result = subprocess.run([sys.executable, str(script), "--check"], cwd=str(root),
                                capture_output=True, text=True, timeout=60, check=False)
    except (OSError, subprocess.SubprocessError) as exc:
        return {"command": "python3 tools/abi/syscall_abi.py --check",
                "status": "BLOCKED", "reason": str(exc)}
    return {
        "command": "python3 tools/abi/syscall_abi.py --check",
        "status": "PASS" if result.returncode == 0 else "FAIL",
        "exit_code": result.returncode,
        "stdout": result.stdout.strip(),
        "stderr": result.stderr.strip(),
    }


def run_check(root: Path, *, baseline: str | None = None,
              linux_uapi_baseline: str | None = None) -> tuple[dict[str, Any], int]:
    report = build_inventory(root, linux_uapi_baseline=linux_uapi_baseline)
    failures: list[str] = []
    if report["duplicate_registrations"]:
        failures.append(f"{len(report['duplicate_registrations'])} duplicate active registration(s)")
    if report["unresolved_macros"]:
        failures.append(f"{len(report['unresolved_macros'])} unresolved macro(s)")
    if report["unresolved_conditional_expressions"]:
        failures.append(f"{len(report['unresolved_conditional_expressions'])} unresolved "
                        "conditional expression(s)")
    if report["integrity_issues"]:
        failures.append(f"{len(report['integrity_issues'])} integrity issue(s)")
    native_abi = _run_native_abi_check(root)
    if native_abi["status"] == "FAIL":
        failures.append("native syscall ABI checker failed")
    comparison = None
    if baseline:
        baseline_path = Path(baseline)
        if not baseline_path.is_absolute():
            baseline_path = (Path.cwd() / baseline_path)
            if not baseline_path.is_file():
                baseline_path = root / baseline
        if not baseline_path.is_file():
            raise CoverageError("baseline report is missing", path=baseline)
        try:
            before = json.loads(baseline_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            raise CoverageError(f"invalid baseline report JSON: {exc}", path=baseline,
                                line=exc.lineno)
        comparison = compare_inventories(before, report)
        if not comparison["comparison"]["identical"]:
            failures.append("inventory differs from supplied baseline report")
    result = {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_ID,
        "status": "PASS" if not failures else "FAIL",
        "inventory_generated": True,
        "failures": failures,
        "summary": report["summary"],
        "native_abi_lock_check": native_abi,
        "comparison_against_baseline": comparison["comparison"] if comparison else None,
        "classification": ("Differences are reported for review and are not automatically "
                           "treated as ABI violations unless an existing contract requires it."),
    }
    return result, (0 if not failures else 1)


def _write_output(text: str, output: str | None) -> None:
    if output:
        path = Path(output)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text + ("" if text.endswith("\n") else "\n"), encoding="utf-8")
    else:
        sys.stdout.write(text + ("" if text.endswith("\n") else "\n"))


def _resolve_repo_root(value: str | None) -> Path:
    if value:
        return Path(value).resolve()
    return Path(__file__).resolve().parents[2]


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="BH-SC-COV-001 deterministic syscall coverage inventory")
    parser.add_argument("--repo-root", default=None,
                        help="repository root (default: repository containing this tool)")
    sub = parser.add_subparsers(dest="command", required=True)

    report_p = sub.add_parser("report", help="generate coverage inventory")
    report_p.add_argument("--format", choices=("json", "markdown"), default="json")
    report_p.add_argument("--output", default=None, help="write report to this path")
    report_p.add_argument("--linux-uapi-baseline", default=None,
                          help="optional offline Linux UAPI baseline JSON with provenance")

    compare_p = sub.add_parser("compare", help="compare two generated JSON inventories")
    compare_p.add_argument("--before", required=True)
    compare_p.add_argument("--after", required=True)
    compare_p.add_argument("--format", choices=("json", "markdown"), default="json")
    compare_p.add_argument("--output", default=None)

    check_p = sub.add_parser("check", help="generate inventory and fail on parse/integrity issues")
    check_p.add_argument("--baseline", default=None,
                         help="optional previous JSON inventory for regression report")
    check_p.add_argument("--format", choices=("json", "markdown"), default="json")
    check_p.add_argument("--output", default=None)
    check_p.add_argument("--linux-uapi-baseline", default=None)
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    root = _resolve_repo_root(args.repo_root)
    try:
        if args.command == "report":
            report = build_inventory(root, linux_uapi_baseline=args.linux_uapi_baseline)
            if args.format == "json":
                text = json.dumps(report, indent=2, sort_keys=True)
            else:
                text = _render_markdown_report(report)
            _write_output(text, args.output)
            return 0
        if args.command == "compare":
            before_path = Path(args.before)
            after_path = Path(args.after)
            if not before_path.is_file():
                raise CoverageError("before report is missing", path=args.before)
            if not after_path.is_file():
                raise CoverageError("after report is missing", path=args.after)
            try:
                before = json.loads(before_path.read_text(encoding="utf-8"))
                after = json.loads(after_path.read_text(encoding="utf-8"))
            except json.JSONDecodeError as exc:
                raise CoverageError(f"invalid report JSON: {exc}", path=str(exc))
            comparison = compare_inventories(before, after)
            if args.format == "json":
                text = json.dumps(comparison, indent=2, sort_keys=True)
            else:
                text = _render_markdown_compare(comparison)
            _write_output(text, args.output)
            return 0 if comparison["comparison"]["identical"] else 1
        if args.command == "check":
            result, code = run_check(root, baseline=args.baseline,
                                     linux_uapi_baseline=args.linux_uapi_baseline)
            if args.format == "json":
                text = json.dumps(result, indent=2, sort_keys=True)
            else:
                lines = [f"# Syscall Coverage Check: {result['status']}", ""]
                if result["failures"]:
                    lines.extend(f"- {failure}" for failure in result["failures"])
                else:
                    lines.append("No parse, integrity or duplicate-registration failures.")
                lines.append("")
                lines.append(f"- Native ABI lock check: `{result['native_abi_lock_check']['status']}`")
                lines.append(f"- Upstream Linux baseline: "
                             f"`{result['summary']['upstream_linux_baseline_status']}`")
                text = "\n".join(lines)
            _write_output(text, args.output)
            return code
    except CoverageError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return exc.exit_code
    except Exception as exc:  # Defensive: fail clearly rather than emit partial evidence.
        print(f"ERROR: unexpected failure in syscall coverage engine: {exc}", file=sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    sys.exit(main())
