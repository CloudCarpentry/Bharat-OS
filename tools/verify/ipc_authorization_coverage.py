#!/usr/bin/env python3
"""Static IPC authorization and capability evidence coverage engine.

BH-CAP-P0-004A.  This tool reads checked-in C sources, service catalog and
contract headers.  It does not compile, execute, or modify any service.  Static
evidence found by this tool is not proof of complete authorization correctness.
"""

from __future__ import annotations

import argparse
import ast
import json
import re
import subprocess
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

try:
    import yaml
except ImportError:  # pragma: no cover
    yaml = None

SCHEMA_VERSION = 1
TOOL_NAME = "BH-CAP-P0-004A"

EVIDENCE_FOUND = "EVIDENCE_FOUND"
UNKNOWN = "UNKNOWN"
REVIEW_REQUIRED = "REVIEW_REQUIRED"
BLOCKED = "BLOCKED"
NOT_RUN = "NOT_RUN"
DOCUMENTED_EXEMPTION = "DOCUMENTED_EXEMPTION"

SERVICES_CATALOG = "interface/contracts/services_catalog.yaml"
MATURITY_MANIFEST = "interface/contracts/implementation_maturity.json"
POLICY_FILE = "interface/contracts/ipc_authorization_policy.yaml"

FOUNDATIONAL_SERVICES = ("namesvc", "process_manager", "servicemgr", "vm_manager", "devmgr")

FOUNDATIONAL_CONFIGS: dict[str, dict[str, Any]] = {
    "namesvc": {
        "display_name": "Name service",
        "directory": "core/services/namesvc",
        "dispatch_files": ["core/services/namesvc/src/ipc_dispatch.c"],
        "dispatch_functions": ["namesvc_ipc_handle_request"],
        "entry_files": ["core/services/namesvc/main.c"],
        "expected_contract": "interface/include/bharat/uapi/namesvc/contract.h",
    },
    "process_manager": {
        "display_name": "Process manager",
        "directory": "core/services/process_manager",
        "dispatch_files": ["core/services/process_manager/process_manager.c"],
        "dispatch_functions": ["process_manager_loop"],
        "entry_files": [
            "core/services/process_manager/main.c",
            "core/services/process_manager/system_info_service.c",
        ],
        "expected_contract": "interface/include/bharat/uapi/process_manager/contract.h",
    },
    "servicemgr": {
        "display_name": "Service manager",
        "directory": "core/services/servicemgr",
        "dispatch_files": ["core/services/servicemgr/servicemgr.c"],
        "dispatch_functions": ["servicemgr_poll_once"],
        "entry_files": ["core/services/servicemgr/main.c"],
        "expected_contract": "interface/include/bharat/uapi/servicemgr/contract.h",
    },
    "vm_manager": {
        "display_name": "VM manager",
        "directory": "core/services/vm_manager",
        "dispatch_files": ["core/services/vm_manager/vm_manager.c"],
        "dispatch_functions": ["bh_vm_manager_poll_once", "serve_request", "request_size"],
        "primary_dispatcher": "bh_vm_manager_poll_once",
        "entry_files": ["core/services/vm_manager/main.c"],
        "expected_contract": "interface/include/bharat/uapi/vm_manager/contract.h",
    },
    "devmgr": {
        "display_name": "Device manager",
        "directory": "core/services/devmgr",
        "dispatch_files": ["core/services/devmgr/devmgr_core.c"],
        "dispatch_functions": ["devmgr_handle_message"],
        "entry_files": ["core/services/devmgr/main.c"],
        "expected_contract": "interface/include/bharat/uapi/devmgr/contract.h",
    },
}

CAPABILITY_UTILITIES = {
    "core/lib/cap/src/cap_validate.c": "canonical capability validation utility",
    "core/lib/cap/src/cap_authz.c": "canonical service dispatch authorization utility",
}

KEYWORDS = {
    "if", "else", "for", "while", "switch", "case", "default", "return", "sizeof",
    "do", "break", "continue", "goto", "typedef", "struct", "enum", "union",
    "static", "const", "volatile", "unsigned", "signed", "void", "int", "char",
    "bool", "true", "false", "NULL", "defined",
}

NOISE_CALLS = {
    "memset", "memzero", "devmgr_memzero", "local_memset", "local_memset",
    "sizeof", "va_end", "va_start", "printf", "snprintf", "strlen", "strcmp",
    "strncmp", "strncpy", "copy_text", "devmgr_copy_ascii_field",
}


class CoverageInputError(Exception):
    """Input cannot be read or parsed safely."""

    def __init__(self, message: str, exit_code: int = 2) -> None:
        super().__init__(message)
        self.exit_code = exit_code


@dataclass
class FunctionDef:
    name: str
    file: str
    body: str
    body_start: int
    start_line: int
    end_line: int
    params: str
    guards: list[str] = field(default_factory=list)


@dataclass
class SymbolDef:
    name: str
    value: int | None
    file: str
    line: int
    kind: str
    enum_name: str | None = None


def _read_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise CoverageInputError(f"cannot read {path}: {exc}") from exc


def _strip_c_comments(text: str) -> str:
    """Replace C comments with spaces while keeping newlines and offsets."""
    out: list[str] = []
    i = 0
    n = len(text)
    state = "normal"
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "normal":
            if ch == "/" and nxt == "/":
                out.append("  ")
                i += 2
                state = "line"
                continue
            if ch == "/" and nxt == "*":
                out.append("  ")
                i += 2
                state = "block"
                continue
            if ch == '"':
                out.append(ch)
                i += 1
                state = "string"
                continue
            if ch == "'":
                out.append(ch)
                i += 1
                state = "char"
                continue
            out.append(ch)
            i += 1
        elif state == "line":
            if ch == "\n":
                out.append(ch)
                state = "normal"
            else:
                out.append(" ")
            i += 1
        elif state == "block":
            if ch == "*" and nxt == "/":
                out.append("  ")
                i += 2
                state = "normal"
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
        elif state == "string":
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == '"':
                state = "normal"
            i += 1
        elif state == "char":
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == "'":
                state = "normal"
            i += 1
    return "".join(out)


def _skip_quoted(text: str, i: int) -> int:
    quote = text[i]
    i += 1
    while i < len(text):
        if text[i] == "\\":
            i += 2
            continue
        if text[i] == quote:
            return i + 1
        i += 1
    return i


def _find_matching(text: str, open_idx: int, open_ch: str = "{", close_ch: str = "}") -> int:
    depth = 0
    i = open_idx
    while i < len(text):
        ch = text[i]
        if ch in "\"'":
            i = _skip_quoted(text, i)
            continue
        if ch == open_ch:
            depth += 1
        elif ch == close_ch:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def _line_at(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def _guards_by_line(raw_text: str) -> list[list[str]]:
    lines = raw_text.splitlines()
    guards: list[list[str]] = []
    stack: list[str] = []
    for line in lines:
        stripped = line.strip()
        guards.append(list(stack))
        if re.match(r"#\s*(?:if|ifdef|ifndef)\b", stripped):
            expr = re.sub(r"^#\s*(?:if|ifdef|ifndef)\s*", "", stripped).strip()
            stack.append(expr)
        elif re.match(r"#\s*elif\b", stripped):
            expr = re.sub(r"^#\s*elif\s*", "", stripped).strip()
            if stack:
                stack[-1] = expr
            else:
                stack.append(expr)
        elif re.match(r"#\s*else\b", stripped):
            if stack:
                stack[-1] = f"!({stack[-1]})"
        elif re.match(r"#\s*endif\b", stripped):
            if stack:
                stack.pop()
    return guards


def extract_functions(text: str, rel_file: str, raw_text: str | None = None) -> dict[str, FunctionDef]:
    clean = _strip_c_comments(text)
    guard_map = _guards_by_line(raw_text if raw_text is not None else text)
    functions: dict[str, FunctionDef] = {}
    name_re = re.compile(
        r"(?m)^[ \t]*(?:(?:[A-Za-z_]\w*|__attribute__\s*\(\([^)]*\)\))[ \t\*]+)+"
        r"([A-Za-z_]\w*)\s*\("
    )
    for match in name_re.finditer(clean):
        name = match.group(1)
        if name in KEYWORDS:
            continue
        open_paren = match.end() - 1
        close_paren = _find_matching(clean, open_paren, "(", ")")
        if close_paren < 0:
            continue
        after = close_paren + 1
        while True:
            m = re.match(r"\s*__attribute__\s*\(\([^)]*\)\)", clean[after:])
            if not m:
                break
            after += m.end()
        rest = clean[after:]
        leading = len(rest) - len(rest.lstrip())
        brace_idx = after + leading
        if brace_idx >= len(clean) or clean[brace_idx] != "{":
            continue
        close_brace = _find_matching(clean, brace_idx)
        if close_brace < 0:
            raise CoverageInputError(f"unterminated function body for {name} in {rel_file}")
        body = clean[brace_idx + 1:close_brace]
        start_line = _line_at(clean, match.start(1))
        end_line = _line_at(clean, close_brace)
        params = clean[open_paren + 1:close_paren]
        fn = FunctionDef(
            name=name,
            file=rel_file,
            body=body,
            body_start=brace_idx + 1,
            start_line=start_line,
            end_line=end_line,
            params=params,
            guards=guard_map[start_line - 1] if 0 <= start_line - 1 < len(guard_map) else [],
        )
        # Keep the longest definition if a name is repeated (e.g. weak fallback).
        if name not in functions or len(body) > len(functions[name].body):
            functions[name] = fn
    return functions


def _parse_int_expr(expr: str, env: dict[str, int]) -> int | None:
    expr = expr.strip()
    expr = re.sub(r"\(\s*(?:uint32_t|uint64_t|unsigned|int|u|U)\s*\)", "", expr)
    expr = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", expr)
    try:
        tree = ast.parse(expr, mode="eval")
    except (SyntaxError, ValueError):
        return None

    def ev(node: ast.AST) -> int:
        if isinstance(node, ast.Expression):
            return ev(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, int):
            return int(node.value)
        if isinstance(node, ast.Name):
            if node.id in env:
                return env[node.id]
            raise ValueError(node.id)
        if isinstance(node, ast.UnaryOp):
            val = ev(node.operand)
            if isinstance(node.op, ast.USub):
                return -val
            if isinstance(node.op, ast.UAdd):
                return val
            if isinstance(node.op, ast.Invert):
                return ~val
            raise ValueError("unary")
        if isinstance(node, ast.BinOp):
            left = ev(node.left)
            right = ev(node.right)
            op = node.op
            if isinstance(op, ast.Add):
                return left + right
            if isinstance(op, ast.Sub):
                return left - right
            if isinstance(op, ast.Mult):
                return left * right
            if isinstance(op, (ast.Div, ast.FloorDiv)):
                if right == 0:
                    raise ValueError("zero")
                return int(left / right)
            if isinstance(op, ast.Mod):
                return left % right
            if isinstance(op, ast.LShift):
                return left << right
            if isinstance(op, ast.RShift):
                return left >> right
            if isinstance(op, ast.BitOr):
                return left | right
            if isinstance(op, ast.BitAnd):
                return left & right
            if isinstance(op, ast.BitXor):
                return left ^ right
            raise ValueError("binop")
        if isinstance(node, ast.BoolOp):
            vals = [ev(v) for v in node.values]
            if isinstance(node.op, ast.And):
                return int(all(vals))
            if isinstance(node.op, ast.Or):
                return int(any(vals))
        if isinstance(node, ast.Compare) and len(node.ops) == 1:
            left = ev(node.left)
            right = ev(node.comparators[0])
            op = node.ops[0]
            if isinstance(op, ast.Eq):
                return int(left == right)
            if isinstance(op, ast.NotEq):
                return int(left != right)
            if isinstance(op, ast.Lt):
                return int(left < right)
            if isinstance(op, ast.LtE):
                return int(left <= right)
            if isinstance(op, ast.Gt):
                return int(left > right)
            if isinstance(op, ast.GtE):
                return int(left >= right)
        raise ValueError("unsupported")

    try:
        return ev(tree)
    except (ValueError, OverflowError):
        return None


def _index_headers(repo_root: Path) -> tuple[dict[str, SymbolDef], dict[str, list[SymbolDef]], dict[str, list[SymbolDef]]]:
    """Index symbols, enum members and macros from checked-in headers."""
    symbols: dict[str, SymbolDef] = {}
    enum_blocks: dict[str, list[SymbolDef]] = {}
    macros: dict[str, list[SymbolDef]] = {}
    roots = [repo_root / "interface", repo_root / "include", repo_root / "core/services"]
    header_files: list[Path] = []
    for root in roots:
        if root.exists():
            header_files.extend(sorted(root.rglob("*.h")))
    # Deterministic unique list.
    unique_files = sorted({p.resolve(): p for p in header_files}.values(), key=lambda p: p.as_posix())
    for path in unique_files:
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        raw = _read_text(path)
        clean = _strip_c_comments(raw)
        env: dict[str, int] = {}
        # Macros first (two passes allow simple aliases).
        macro_re = re.compile(r"(?m)^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[ \t]+([^\r\n]+)")
        pending: list[tuple[str, str, int]] = []
        for m in macro_re.finditer(raw):
            # Skip function-like macros.
            tail = m.group(0)
            if re.match(r"\s*#[ \t]*define[ \t]+" + re.escape(m.group(1)) + r"\(", tail):
                continue
            pending.append((m.group(1), m.group(2).strip(), _line_at(raw, m.start(1))))
        for _pass in range(2):
            for name, value_expr, line in pending:
                if name in env:
                    continue
                val = _parse_int_expr(value_expr, env)
                if val is not None:
                    env[name] = val
                    sd = SymbolDef(name, val, rel, line, "macro")
                    macros.setdefault(name, []).append(sd)
                    symbols.setdefault(name, sd)
        # Enum blocks.
        enum_re = re.compile(r"\benum\b(?:\s+[A-Za-z_]\w*)?\s*\{")
        for em in enum_re.finditer(clean):
            brace = em.end() - 1
            close = _find_matching(clean, brace)
            if close < 0:
                continue
            block = clean[brace + 1:close]
            block_start = brace + 1
            tag_match = re.match(r"\s*enum\s+([A-Za-z_]\w*)", em.group(0))
            enum_name = tag_match.group(1) if tag_match else None
            members: list[SymbolDef] = []
            cursor = 0
            next_val = 0
            # Split on commas at depth zero.
            parts: list[tuple[int, str]] = []
            depth = 0
            start = 0
            for idx, ch in enumerate(block):
                if ch in "([{":
                    depth += 1
                elif ch in ")]}":
                    depth -= 1
                elif ch == "," and depth == 0:
                    parts.append((start, block[start:idx]))
                    start = idx + 1
            parts.append((start, block[start:]))
            for part_off, part in parts:
                part = part.strip()
                if not part:
                    continue
                # Drop preprocessor directives inside enum.
                part = re.sub(r"(?m)^\s*#.*$", "", part).strip()
                if not part:
                    continue
                em_match = re.match(r"([A-Za-z_]\w*)\s*(?:=\s*(.+))?$", part, re.S)
                if not em_match:
                    continue
                name = em_match.group(1)
                expr = em_match.group(2)
                if expr is not None:
                    val = _parse_int_expr(expr.strip(), env)
                    if val is None:
                        next_val = None
                    else:
                        next_val = val
                elif next_val is not None:
                    val = next_val
                else:
                    val = None
                if val is None:
                    continue
                env[name] = val
                line = _line_at(clean, block_start + block.find(part[: max(1, min(len(part), 12))], part_off))
                # More reliable line: find exact part text after part_off.
                found_at = clean.find(part.split("=")[0].strip(), block_start + part_off)
                if found_at >= 0:
                    line = _line_at(clean, found_at)
                sd = SymbolDef(name, val, rel, line, "enum", enum_name)
                members.append(sd)
                symbols.setdefault(name, sd)
                next_val = val + 1
            if members:
                key = f"{rel}:{enum_name or em.start()}"
                enum_blocks[key] = members
    return symbols, enum_blocks, macros


def _extract_calls(fn: FunctionDef) -> list[dict[str, Any]]:
    body = fn.body
    fp_vars = set(re.findall(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)\s*\(", body))
    # Assignments from a callback field into a local variable.
    for m in re.finditer(r"\b([A-Za-z_]\w*)\s*=\s*[^;]*(?:->|\.)\s*[A-Za-z_]\w*\s*[;?]", body):
        name = m.group(1)
        if name not in KEYWORDS:
            fp_vars.add(name)
    calls: list[dict[str, Any]] = []
    call_re = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
    for m in call_re.finditer(body):
        name = m.group(1)
        if name in KEYWORDS:
            continue
        # Skip occurrences that are part of a declaration of this same function.
        abs_pos = fn.body_start + m.start()
        prefix = body[max(0, m.start() - 80):m.start()]
        member = re.search(r"(?:->|\.)\s*$", prefix)
        indirect = bool(member) or name in fp_vars
        receiver = None
        if member:
            rec_match = re.search(r"([A-Za-z_]\w*)\s*(?:->|\.)\s*$", prefix)
            receiver = rec_match.group(1) if rec_match else None
        # Capture call text up to matching close paren.
        open_paren = fn.body_start + m.end() - 1
        close = _find_matching(_call_context(body, m.end() - 1), 0, "(", ")")
        if close >= 0:
            call_text = body[m.start():m.end() - 1] + body[m.end() - 1:m.end() + close]
        else:
            call_text = body[m.start():m.end()]
        call_line = _line_at(fn.body, m.start())
        calls.append({
            "name": name,
            "line": fn.start_line + call_line - 1,
            "offset": abs_pos,
            "indirect": indirect,
            "receiver": receiver,
            "text": re.sub(r"\s+", " ", call_text).strip(),
            "function": fn.name,
            "file": fn.file,
        })
    return calls


def _call_context(body: str, open_paren_rel: int) -> str:
    return body[open_paren_rel:]


def _extract_switches(fn: FunctionDef) -> list[dict[str, Any]]:
    body = fn.body
    switches: list[dict[str, Any]] = []
    for m in re.finditer(r"\bswitch\s*\(", body):
        open_paren = m.end() - 1
        close_paren = _find_matching(body, open_paren, "(", ")")
        if close_paren < 0:
            continue
        expr = body[open_paren + 1:close_paren].strip()
        rest = body[close_paren + 1:]
        lead = len(rest) - len(rest.lstrip())
        brace = close_paren + 1 + lead
        if brace >= len(body) or body[brace] != "{":
            continue
        close_brace = _find_matching(body, brace)
        if close_brace < 0:
            continue
        cases: list[dict[str, Any]] = []
        i = brace + 1
        depth = 0
        current: dict[str, Any] | None = None
        while i < close_brace:
            ch = body[i]
            if ch in "\"'":
                i = _skip_quoted(body, i)
                continue
            if ch == "{" and depth == 0:
                # Check if this is a nested switch starting here; handled below.
                pass
            if depth == 0 and body.startswith("switch", i) and re.match(r"switch\b", body[i:]) and (i == 0 or not (body[i - 1].isalnum() or body[i - 1] == "_")):
                nested_open = body.find("(", i)
                if nested_open >= 0:
                    nested_close = _find_matching(body, nested_open, "(", ")")
                    if nested_close >= 0:
                        restn = body[nested_close + 1:]
                        leadn = len(restn) - len(restn.lstrip())
                        nb = nested_close + 1 + leadn
                        if nb < len(body) and body[nb] == "{":
                            ne = _find_matching(body, nb)
                            if ne >= 0:
                                i = ne + 1
                                continue
            if depth == 0 and body.startswith("case", i) and re.match(r"case\b", body[i:]) and (i == 0 or not (body[i - 1].isalnum() or body[i - 1] == "_")):
                colon = _find_label_colon(body, i + 4, close_brace)
                if colon < 0:
                    i += 1
                    continue
                label = body[i + 4:colon].strip()
                if current is not None:
                    current["end"] = i
                current = {
                    "label": label,
                    "start": colon + 1,
                    "end": close_brace,
                    "label_offset": fn.body_start + i,
                    "label_line": fn.start_line + _line_at(body, i) - 1,
                }
                cases.append(current)
                i = colon + 1
                continue
            if depth == 0 and body.startswith("default", i) and re.match(r"default\b", body[i:]) and (i == 0 or not (body[i - 1].isalnum() or body[i - 1] == "_")):
                colon = body.find(":", i + 7)
                if colon >= 0 and colon < close_brace:
                    if current is not None:
                        current["end"] = i
                    current = {
                        "label": "default",
                        "start": colon + 1,
                        "end": close_brace,
                        "label_offset": fn.body_start + i,
                        "label_line": fn.start_line + _line_at(body, i) - 1,
                    }
                    i = colon + 1
                    continue
            if ch == "{":
                depth += 1
            elif ch == "}":
                if depth > 0:
                    depth -= 1
            i += 1
        for case in cases:
            if case["label"] == "default":
                continue
            case["body"] = body[case["start"]:case["end"]]
            case["body_offset_start"] = fn.body_start + case["start"]
            case["body_offset_end"] = fn.body_start + case["end"]
            case["switch_expr"] = expr
            case["switches"].append(case) if "switches" in case else None
        switches.append({"expr": expr, "cases": [c for c in cases if c["label"] != "default"],
                         "start": fn.body_start + m.start(), "end": fn.body_start + close_brace})
    return switches


def _find_label_colon(text: str, start: int, limit: int) -> int:
    depth = 0
    i = start
    while i < limit:
        ch = text[i]
        if ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
        elif ch == ":" and depth == 0:
            # Avoid ternary '?' before ':'.
            prev = text[max(0, start):i]
            if "?" in prev and prev.count("?") > prev.count(":"):
                pass
            else:
                return i
        i += 1
    return -1


def _extract_opcode_if_branches(fn: FunctionDef) -> list[dict[str, Any]]:
    body = fn.body
    branches: list[dict[str, Any]] = []
    for m in re.finditer(r"\bif\s*\(", body):
        open_paren = m.end() - 1
        close_paren = _find_matching(body, open_paren, "(", ")")
        if close_paren < 0:
            continue
        cond = body[open_paren + 1:close_paren]
        if "opcode" not in cond:
            continue
        symbols: list[str] = []
        for cm in re.finditer(r"([A-Za-z_]\w*)\s*==\s*([A-Za-z_]\w*)", cond):
            lhs, rhs = cm.group(1), cm.group(2)
            if "opcode" in lhs:
                symbols.append(rhs)
            elif "opcode" in rhs:
                symbols.append(lhs)
        for cm in re.finditer(r"([A-Za-z_]\w*)\s*!=\s*([A-Za-z_]\w*)", cond):
            pass
        if not symbols:
            continue
        rest = body[close_paren + 1:]
        lead = len(rest) - len(rest.lstrip())
        idx = close_paren + 1 + lead
        if idx >= len(body):
            continue
        if body[idx] == "{":
            end = _find_matching(body, idx)
            if end < 0:
                continue
            then_start, then_end = idx + 1, end
            after = end + 1
        else:
            semi = body.find(";", idx)
            if semi < 0:
                continue
            then_start, then_end = idx, semi + 1
            after = semi + 1
        branches.append({
            "symbols": symbols,
            "start": then_start,
            "end": then_end,
            "offset": fn.body_start + m.start(),
            "line": fn.start_line + _line_at(body, m.start()) - 1,
            "negated": False,
            "body": body[then_start:then_end],
        })
        # Optional else branch.
        tail = body[after:]
        em = re.match(r"\s*else\b", tail)
        if em:
            else_pos = after + em.end()
            rest2 = body[else_pos:]
            lead2 = len(rest2) - len(rest2.lstrip())
            eidx = else_pos + lead2
            if eidx < len(body):
                if body[eidx] == "{":
                    eend = _find_matching(body, eidx)
                    if eend >= 0:
                        branches.append({
                            "symbols": symbols,
                            "start": eidx + 1,
                            "end": eend,
                            "offset": fn.body_start + m.start(),
                            "line": fn.start_line + _line_at(body, m.start()) - 1,
                            "negated": True,
                            "body": body[eidx + 1:eend],
                        })
                else:
                    esemi = body.find(";", eidx)
                    if esemi >= 0:
                        branches.append({
                            "symbols": symbols,
                            "start": eidx,
                            "end": esemi + 1,
                            "offset": fn.body_start + m.start(),
                            "line": fn.start_line + _line_at(body, m.start()) - 1,
                            "negated": True,
                            "body": body[eidx:esemi + 1],
                        })
    return branches


def _validation_or_opcode_condition(cond: str) -> bool:
    low = cond.lower()
    validation = (
        "payload_size", "struct_size", "sizeof", "!req", "!msg", "!ctx", "!header",
        "!env", "header_version", "service_id !=", "service_id ==", "!= null",
        "== null", "interface_version",
    )
    if any(tok in low for tok in validation):
        return True
    if "opcode" in low:
        return True
    return False


def _call_conditional(fn: FunctionDef, call_offset: int) -> tuple[bool, str]:
    body = fn.body
    rel_offset = call_offset - fn.body_start
    for m in re.finditer(r"\bif\s*\(", body):
        open_paren = m.end() - 1
        close_paren = _find_matching(body, open_paren, "(", ")")
        if close_paren < 0:
            continue
        cond = body[open_paren + 1:close_paren]
        if _validation_or_opcode_condition(cond):
            continue
        rest = body[close_paren + 1:]
        lead = len(rest) - len(rest.lstrip())
        idx = close_paren + 1 + lead
        if idx >= len(body):
            continue
        if body[idx] == "{":
            end = _find_matching(body, idx)
            if end >= 0 and idx < rel_offset < end:
                return True, re.sub(r"\s+", " ", cond).strip()
        else:
            semi = body.find(";", idx)
            if semi >= 0 and idx <= rel_offset <= semi:
                return True, re.sub(r"\s+", " ", cond).strip()
    line_start = body.rfind("\n", 0, rel_offset) + 1
    line_end = body.find("\n", rel_offset)
    if line_end < 0:
        line_end = len(body)
    line = body[line_start:line_end]
    if "?" in line and ":" in line:
        return True, line.strip()
    return False, ""


def _load_symbols(repo_root: Path) -> tuple[dict[str, SymbolDef], dict[str, list[SymbolDef]], dict[str, list[SymbolDef]]]:
    return _index_headers(repo_root)


def _parse_services_catalog(repo_root: Path) -> tuple[dict[str, Any], dict[str, Any]]:
    path = repo_root / SERVICES_CATALOG
    if not path.exists():
        return {}, {"status": BLOCKED, "path": SERVICES_CATALOG, "reason": "service catalog file not found"}
    if yaml is None:
        raise CoverageInputError("PyYAML is required to parse services_catalog.yaml")
    raw = _read_text(path)
    try:
        data = yaml.safe_load(raw)
    except Exception as exc:
        raise CoverageInputError(f"malformed services catalog {SERVICES_CATALOG}: {exc}") from exc
    if not isinstance(data, dict) or not isinstance(data.get("services"), dict):
        raise CoverageInputError(f"malformed services catalog {SERVICES_CATALOG}: missing services mapping")
    return data["services"], {"status": EVIDENCE_FOUND, "path": SERVICES_CATALOG}


def _load_policy(repo_root: Path) -> dict[str, Any]:
    path = repo_root / POLICY_FILE
    if not path.exists():
        return {"status": "NOT_CONFIGURED", "path": POLICY_FILE, "documented_public_operations": []}
    raw = _read_text(path)
    try:
        data = yaml.safe_load(raw)
    except Exception as exc:
        raise CoverageInputError(f"malformed authorization policy {POLICY_FILE}: {exc}") from exc
    if not isinstance(data, dict):
        raise CoverageInputError(f"malformed authorization policy {POLICY_FILE}: root must be a mapping")
    entries = data.get("documented_public_operations") or []
    if not isinstance(entries, list):
        raise CoverageInputError(f"malformed authorization policy {POLICY_FILE}: documented_public_operations must be a list")
    valid: list[dict[str, Any]] = []
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        authority = entry.get("authority")
        service = entry.get("service")
        op_symbol = entry.get("operation_symbol")
        if not isinstance(authority, str) or not isinstance(service, str) or not isinstance(op_symbol, str):
            continue
        authority_path = (repo_root / authority).resolve()
        try:
            authority_path.relative_to(repo_root.resolve())
        except ValueError:
            continue
        if not authority_path.exists() or authority_path.suffix.lower() not in {".md", ".yaml", ".yml"}:
            continue
        authority_text = _read_text(authority_path)
        if service not in authority_text and op_symbol not in authority_text:
            continue
        valid.append({
            "service": service,
            "operation_symbol": op_symbol,
            "authority": authority,
            "reason": entry.get("reason", "documented public operation"),
            "status": DOCUMENTED_EXEMPTION,
        })
    return {"status": EVIDENCE_FOUND, "path": POLICY_FILE, "documented_public_operations": valid}


def _parse_bidl(repo_root: Path) -> dict[int, dict[str, Any]]:
    result: dict[int, dict[str, Any]] = {}
    root = repo_root / "interface/idl"
    if not root.exists():
        return result
    for path in sorted(root.rglob("*.bidl")):
        raw = _read_text(path)
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        for m in re.finditer(r"\bservice\s+([A-Za-z_][\w.]*)\s*=\s*(\d+)\s*\{", raw):
            service_name = m.group(1)
            service_id = int(m.group(2))
            brace = m.end() - 1
            close = _find_matching(raw, brace)
            body = raw[brace + 1:close if close >= 0 else len(raw)]
            rpcs = []
            for rm in re.finditer(r"\brpc\s+([A-Za-z_]\w*)\s*\(", body):
                rpcs.append({"name": rm.group(1), "line": _line_at(raw, brace + 1 + rm.start())})
            result[service_id] = {
                "service_name": service_name,
                "service_id": service_id,
                "rpc": rpcs,
                "file": rel,
                "line": _line_at(raw, m.start()),
            }
    return result


def _normalize_name(name: str) -> str:
    return re.sub(r"[^a-z0-9]", "", name.lower())


def _parse_authz_descriptors(repo_root: Path, service_files: list[Path]) -> dict[str, list[dict[str, Any]]]:
    """Find static bharat_service_authz_desc_t tables and map opcode symbol to entries."""
    by_symbol: dict[str, list[dict[str, Any]]] = defaultdict(list)
    pattern = re.compile(r"(?:static\s+)?(?:const\s+)?bharat_service_authz_desc_t\s+([A-Za-z_]\w*)\s*\[\s*\]\s*=\s*\{")
    for path in service_files:
        raw = _read_text(path)
        clean = _strip_c_comments(raw)
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        for m in pattern.finditer(clean):
            table_name = m.group(1)
            brace = m.end() - 1
            close = _find_matching(clean, brace)
            if close < 0:
                continue
            block = clean[brace + 1:close]
            block_start = brace + 1
            # Parse top-level initializer entries.
            depth = 0
            start = 0
            entries: list[tuple[int, str]] = []
            for idx, ch in enumerate(block):
                if ch == "{":
                    if depth == 0:
                        start = idx
                    depth += 1
                elif ch == "}":
                    depth -= 1
                    if depth == 0:
                        entries.append((start, block[start + 1:idx]))
            for entry_off, entry in entries:
                op = re.search(r"\.opcode\s*=\s*([A-Za-z_]\w*)", entry)
                if not op:
                    continue
                rights = re.search(r"\.required_rights\s*=\s*([A-Za-z0-9_\s|\*]+?)(?:,|\n|$)", entry)
                obj = re.search(r"\.object_type\s*=\s*([A-Za-z0-9_]+)", entry)
                feat = re.search(r"\.required_feature_cap\s*=\s*([A-Za-z0-9_]+)", entry)
                by_symbol[op.group(1)].append({
                    "table": table_name,
                    "object_type": obj.group(1) if obj else None,
                    "required_rights": re.sub(r"\s+", " ", rights.group(1)).strip() if rights else None,
                    "required_feature_cap": feat.group(1) if feat else None,
                    "file": rel,
                    "line": _line_at(clean, block_start + entry_off),
                })
    return by_symbol


# The kernel compares two capabilities (BH_CAP_OP_SAME_OBJECT): object, rights and liveness at once.
KERNEL_OBJECT_CHECK = "ipc_same_object"


def _auth_like(name: str) -> bool:
    low = name.lower()
    return any(tok in low for tok in (
        "authorize", "authz", "cap_validate", "service_dispatch_authorize",
        "check_cap", "ipc_auth", KERNEL_OBJECT_CHECK,
    ))


def _service_files(repo_root: Path, directory: Path) -> tuple[list[Path], list[Path]]:
    prod: list[Path] = []
    tests: list[Path] = []
    if not directory.exists():
        return prod, tests
    for path in sorted(directory.rglob("*.c")):
        rel_parts = path.relative_to(directory).parts
        if "tests" in rel_parts or any(part.startswith("test_") for part in rel_parts):
            tests.append(path)
        else:
            prod.append(path)
    return prod, tests


def _read_function_maps(repo_root: Path, files: list[Path]) -> tuple[dict[str, FunctionDef], dict[str, list[FunctionDef]], list[tuple[str, str]]]:
    funcs: dict[str, FunctionDef] = {}
    per_file: dict[str, list[FunctionDef]] = {}
    file_texts: list[tuple[str, str]] = []
    for path in sorted(files):
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        raw = _read_text(path)
        clean = _strip_c_comments(raw)
        file_texts.append((rel, clean))
        extracted = extract_functions(raw, rel, raw)
        per_file[rel] = list(extracted.values())
        for name, fn in extracted.items():
            existing = funcs.get(name)
            if existing is None or len(fn.body) > len(existing.body):
                funcs[name] = fn
    return funcs, per_file, file_texts


def _service_identity(repo_root: Path, service_dir: Path, prod_texts: list[tuple[str, str]]) -> list[str]:
    constants: list[str] = []
    patterns = [
        r"\.service_id\s*=\s*([A-Z][A-Z0-9_]+)",
        r"service_id\s*!=\s*([A-Z][A-Z0-9_]+)",
        r"service_id\s*==\s*([A-Z][A-Z0-9_]+)",
        r"namesvc_register\s*\([^,]+,\s*([A-Z][A-Z0-9_]+)",
    ]
    for _rel, text in prod_texts:
        for pat in patterns:
            for m in re.finditer(pat, text):
                name = m.group(1)
                if any(tok in name for tok in ("SERVICE", "PROCESS_MANAGER", "NAMESVC", "VM_MANAGER", "DEVMGR", "SERVICEMGR")):
                    if name not in constants and name not in {
                        "BHARAT_IPC_HEADER_VERSION_V1", "BH_IPC_RECEIVE_ENVELOPE_VERSION_V1",
                    }:
                        constants.append(name)
    return constants


def _service_contract_info(repo_root: Path, service_name: str, service_dir: Path) -> list[str]:
    headers: list[Path] = []
    roots = [repo_root / "interface/include", repo_root / "include"]
    for root in roots:
        if root.exists():
            for path in sorted(root.rglob("*.h")):
                if service_name in path.as_posix().lower() or service_dir.name in path.as_posix().lower():
                    headers.append(path)
    return [p.resolve().relative_to(repo_root.resolve()).as_posix() for p in sorted(set(headers))]


def _find_opcode_branches_for_fn(fn: FunctionDef, known_symbols: set[str]) -> list[dict[str, Any]]:
    return _extract_opcode_if_branches(fn)


def _case_bodies_for_symbol(fn: FunctionDef, symbol: str) -> list[dict[str, Any]]:
    bodies: list[dict[str, Any]] = []
    for sw in _extract_switches(fn):
        for case in sw["cases"]:
            if case["label"] == symbol:
                bodies.append({
                    "body": case["body"],
                    "start": case["body_offset_start"],
                    "end": case["body_offset_end"],
                    "line": case["label_line"],
                    "kind": "switch_case",
                })
    for branch in _extract_opcode_if_branches(fn):
        applies = symbol in branch["symbols"]
        if branch["negated"]:
            applies = not applies
        if applies and not branch["negated"]:
            bodies.append({
                "body": branch["body"],
                "start": fn.body_start + branch["start"],
                "end": fn.body_start + branch["end"],
                "line": branch["line"],
                "kind": "opcode_if_branch",
            })
    return bodies


def _dispatcher_calls_for_symbol(fn: FunctionDef, symbol: str, all_symbols: list[str]) -> list[dict[str, Any]]:
    """Return calls in dispatcher assigned to this op or shared outside op branches."""
    switches = _extract_switches(fn)
    case_ranges: list[dict[str, Any]] = []
    for sw in switches:
        for case in sw["cases"]:
            case_ranges.append({
                "symbol": case["label"],
                "start": case["body_offset_start"],
                "end": case["body_offset_end"],
            })
    branches = _extract_opcode_if_branches(fn)
    calls = _extract_calls(fn)
    assigned: list[dict[str, Any]] = []
    for call in calls:
        off = call["offset"]
        # Innermost switch case containing the call wins.
        containing_cases = [c for c in case_ranges if c["start"] <= off < c["end"]]
        if containing_cases:
            smallest = min(containing_cases, key=lambda c: c["end"] - c["start"])
            if smallest["symbol"] == symbol:
                assigned.append({**call, "scope": "case"})
            continue
        containing_branches = [b for b in branches if fn.body_start + b["start"] <= off < fn.body_start + b["end"]]
        if containing_branches:
            smallest_b = min(containing_branches, key=lambda b: b["end"] - b["start"])
            applies = symbol in smallest_b["symbols"]
            if smallest_b["negated"]:
                applies = not applies
            if applies:
                assigned.append({**call, "scope": "opcode_branch"})
            continue
        assigned.append({**call, "scope": "shared_dispatcher"})
    return assigned


def _calls_in_text(fn_name: str, fn_file: str, body: str, offset: int, base_line: int) -> list[dict[str, Any]]:
    temp = FunctionDef(fn_name, fn_file, body, offset, base_line, base_line + body.count("\n"), "")
    return _extract_calls(temp)


def _select_handler(symbol: str, case_calls: list[dict[str, Any]], all_service_calls_by_name: dict[str, list[dict[str, Any]]]) -> dict[str, Any] | None:
    utility_prefixes = ("bharat_ipc_", "bh_ipc_", "bharat_cap_", "bh_user_handle_", "bharat_service_dispatch_", "now_ns")
    candidates = [
        c for c in case_calls
        if not _auth_like(c["name"])
        and c["name"] not in NOISE_CALLS
        and not c["name"].startswith(utility_prefixes)
    ]
    # Prefer operation-specific case calls over opcode-branch cleanup calls.
    candidates.sort(key=lambda c: (0 if c.get("scope") == "case" else 1, c.get("line", 0)))
    suffix = symbol.split("_OP_")[-1].lower() if "_OP_" in symbol else ""
    if suffix:
        for c in candidates:
            if suffix in c["name"].lower():
                return c
    for c in candidates:
        if "handle_" in c["name"] or "_handle_" in c["name"] or "stage_" in c["name"]:
            return c
    if suffix:
        # Look through the service for an unambiguous handler-like call with the op suffix.
        matches: list[dict[str, Any]] = []
        for _name, calls in all_service_calls_by_name.items():
            for call in calls:
                low = call["name"].lower()
                if suffix in low and ("handle" in low or "_op_" in low) and not _auth_like(call["name"]):
                    matches.append(call)
        if matches:
            unique_names = sorted({m["name"] for m in matches})
            if len(unique_names) == 1:
                first = min(matches, key=lambda c: (c["file"], c["line"], c["name"]))
                return {**first, "scope": "suffix_resolved"}
    if candidates:
        return candidates[0]
    return None


def _parse_test_references(repo_root: Path, service_name: str, service_dir: Path, symbols: list[str], service_files: list[Path]) -> list[dict[str, Any]]:
    refs: list[dict[str, Any]] = []
    candidate_files: list[Path] = []
    candidate_files.extend(service_files)
    for root in [service_dir / "tests", repo_root / "quality/tests"]:
        if root.exists():
            candidate_files.extend(sorted(root.rglob("*.c")))
    unique = sorted({p.resolve(): p for p in candidate_files if p.exists()}.values(), key=lambda p: p.as_posix())
    symbol_set = set(symbols)
    for path in unique:
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        raw = _read_text(path)
        clean = _strip_c_comments(raw)
        found: list[str] = []
        for sym in sorted(symbol_set):
            if re.search(r"\b" + re.escape(sym) + r"\b", clean):
                found.append(sym)
        if found or (service_name and re.search(r"\b" + re.escape(service_name) + r"\b", clean)):
            refs.append({
                "file": rel,
                "symbols": found,
                "line": 1,
            })
        for call_name in ("bharat_cap_set_validate_backend_for_tests", "bharat_cap_register_authority_resolver"):
            for m in re.finditer(r"\b" + call_name + r"\s*\(\s*([A-Za-z_]\w*)", clean):
                refs.append({
                    "file": rel,
                    "symbols": [call_name],
                    "line": _line_at(raw, m.start()),
                    "registration": call_name,
                    "resolver": m.group(1),
                    "test_only": True,
                })
    return refs


def _resolver_evidence(repo_root: Path, prod_texts: list[tuple[str, str]], test_refs: list[dict[str, Any]]) -> dict[str, Any]:
    production = []
    test_only = []
    for rel, clean in prod_texts:
        for m in re.finditer(r"\bbharat_cap_register_authority_resolver\s*\(\s*([A-Za-z_]\w*)", clean):
            production.append({
                "resolver": m.group(1),
                "registration": "bharat_cap_register_authority_resolver",
                "file": rel,
                "line": _line_at(clean, m.start()),
                "kind": "production_service_resolver",
            })
        for m in re.finditer(r"\b([A-Za-z_]\w*)\s*=\s*default_authorize\b", clean):
            production.append({
                "resolver": m.group(1),
                "registration": "authority_ops_default_authorize",
                "file": rel,
                "line": _line_at(clean, m.start()),
                "kind": "indirect_authority_callback",
            })
    for ref in test_refs:
        if ref.get("test_only"):
            test_only.append(ref)
    # Canonical resolver registration elsewhere in the repository.
    canonical = None
    for rel in ("core/kernel/src/cap/cap_cspace.c", "core/lib/cap/src/cap_validate.c"):
        path = repo_root / rel
        if path.exists():
            clean = _strip_c_comments(_read_text(path))
            m = re.search(r"\bbharat_cap_register_authority_resolver\s*\(\s*([A-Za-z_]\w*)", clean)
            if m and rel == "core/kernel/src/cap/cap_cspace.c":
                canonical = {
                    "resolver": m.group(1),
                    "registration": "bharat_cap_register_authority_resolver",
                    "file": rel,
                    "line": _line_at(clean, m.start()),
                    "kind": "canonical_kernel_resolver",
                }
                break
    if production:
        status = EVIDENCE_FOUND
        note = "production resolver registration or default resolver assignment found in service source"
    elif canonical:
        status = EVIDENCE_FOUND
        note = "service uses canonical capability validation; repository contains a canonical resolver registration"
    else:
        status = UNKNOWN
        note = "no production resolver registration found"
    return {
        "status": status,
        "production": production,
        "canonical": canonical,
        "host_test_resolver": test_only,
        "host_test_resolver_status": EVIDENCE_FOUND if test_only else UNKNOWN,
        "note": note,
    }


def _canonical_utility_info(repo_root: Path) -> dict[str, Any]:
    info: dict[str, Any] = {}
    for rel, desc in CAPABILITY_UTILITIES.items():
        path = repo_root / rel
        if path.exists():
            raw = _read_text(path)
            clean = _strip_c_comments(raw)
            info[rel] = {
                "path": rel,
                "description": desc,
                "uses_indirect_resolver": "g_authority_resolver" in clean or "g_test_backend" in clean,
                "line": 1,
            }
    return info


def _bounded_forward_trace(
    roots: list[str],
    funcs: dict[str, FunctionDef],
    max_depth: int = 3,
) -> list[dict[str, Any]]:
    visited: set[str] = set()
    order: list[dict[str, Any]] = []
    queue: list[tuple[str, int, str]] = [(name, 0, "seed") for name in roots if name in funcs]
    while queue:
        name, depth, via = queue.pop(0)
        if name in visited or depth > max_depth:
            continue
        visited.add(name)
        fn = funcs[name]
        order.append({"function": fn, "depth": depth, "via": via})
        if depth == max_depth:
            continue
        calls = _extract_calls(fn)
        for call in calls:
            callee = call["name"]
            if callee in funcs and callee not in visited:
                queue.append((callee, depth + 1, f"{fn.name}:{call['line']}"))
    return order


def _bounded_upstream_trace(
    target: str,
    reverse_edges: dict[str, list[tuple[str, int]]],
    funcs: dict[str, FunctionDef],
    max_depth: int = 3,
) -> list[dict[str, Any]]:
    visited: set[str] = set()
    order: list[dict[str, Any]] = []
    queue: list[tuple[str, int]] = [(target, 0)]
    while queue:
        name, depth = queue.pop(0)
        if name in visited or depth > max_depth or name not in funcs:
            continue
        visited.add(name)
        order.append({"function": funcs[name], "depth": depth})
        if depth == max_depth:
            continue
        for caller, line in reverse_edges.get(name, []):
            if caller not in visited:
                queue.append((caller, depth + 1))
    return order


def _has_any(text: str, tokens: Iterable[str]) -> list[str]:
    found: list[str] = []
    for tok in tokens:
        if tok.endswith("_"):
            for m in re.finditer(re.escape(tok) + r"[A-Za-z0-9_]+", text):
                value = m.group(0)
                if value not in found:
                    found.append(value)
        elif tok in text and tok not in found:
            found.append(tok)
    return found


def _has_any_context(text: str, tokens: Iterable[str], context_pattern: str) -> list[str]:
    """Match tokens near a line that contains an authorization context word."""
    lines = text.splitlines()
    context_lines = [i for i, line in enumerate(lines) if re.search(context_pattern, line, re.I)]
    if not context_lines:
        return []
    window: set[int] = set()
    for idx in context_lines:
        for j in range(max(0, idx - 5), min(len(lines), idx + 6)):
            window.add(j)
    tokens_list = list(tokens)
    found: list[str] = []
    for j in sorted(window):
        for tok in _has_any(lines[j], tokens_list):
            if tok not in found:
                found.append(tok)
    return found


def _evidence_status(found: bool, unknown_status: str = UNKNOWN) -> str:
    return EVIDENCE_FOUND if found else unknown_status


def _analyze_service(
    repo_root: Path,
    service_name: str,
    display_name: str,
    service_dir: Path,
    dispatch_files: list[str],
    dispatch_functions: list[str],
    entry_files: list[str],
    expected_contract: str | None,
    catalog_entry: dict[str, Any] | None,
    symbols_index: dict[str, SymbolDef],
    enum_blocks: dict[str, list[SymbolDef]],
    macros: dict[str, list[SymbolDef]],
    bidl_index: dict[int, dict[str, Any]],
    policy: dict[str, Any],
    canonical_utils: dict[str, Any],
    service_test_cache: dict[str, list[dict[str, Any]]] | None = None,
) -> dict[str, Any]:
    prod_files, test_files = _service_files(repo_root, service_dir)
    all_c_files = prod_files + test_files
    funcs, per_file, prod_texts = _read_function_maps(repo_root, prod_files)
    test_texts: list[tuple[str, str]] = []
    for path in sorted(test_files):
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        test_texts.append((rel, _strip_c_comments(_read_text(path))))
    dispatch_set = set(dispatch_functions)
    # Resolve primary dispatchers.
    dispatcher_fns: list[FunctionDef] = []
    for fname in dispatch_functions:
        if fname in funcs:
            dispatcher_fns.append(funcs[fname])
    if not dispatcher_fns:
        # Fallback: choose any function in listed dispatch files with an opcode switch.
        for rel in dispatch_files:
            for fn in per_file.get(rel, []):
                if any("opcode" in sw["expr"] for sw in _extract_switches(fn)) or _extract_opcode_if_branches(fn):
                    dispatcher_fns.append(fn)
    if not dispatcher_fns:
        early_unsupported: list[dict[str, Any]] = []
        for rel, _clean in prod_texts:
            for fn in per_file.get(rel, []):
                has_opcode = "opcode" in fn.body
                has_table_dispatch = bool(re.search(r"\b(?:desc|entry|op_desc)\s*->\s*handler\s*\(", fn.body))
                has_indirect = any(
                    c["indirect"] and any(tok in c["name"].lower() for tok in ("handler", "dispatch", "operation", "op"))
                    for c in _extract_calls(fn)
                )
                name_looks_like_dispatch = any(
                    tok in fn.name.lower() for tok in ("dispatch", "handle", "request", "serve", "answer", "execute")
                )
                if has_opcode and (has_table_dispatch or has_indirect) and name_looks_like_dispatch:
                    early_unsupported.append({
                        "kind": "indirect_dispatch",
                        "service": service_name,
                        "function": fn.name,
                        "file": rel,
                        "line": fn.start_line,
                        "status": REVIEW_REQUIRED,
                        "reason": "opcode-driven dispatch through an indirect callback or descriptor table is not resolved by this analyzer",
                    })
        if not early_unsupported:
            early_unsupported.append({
                "kind": "no_supported_dispatch_pattern",
                "service": service_name,
                "reason": "no supported opcode switch or if-branch dispatch pattern found",
            })
        return {
            "service": service_name,
            "display_name": display_name,
            "directory": service_dir.resolve().relative_to(repo_root.resolve()).as_posix(),
            "status": "NO_SUPPORTED_DISPATCH_PATTERN",
            "operations": [],
            "unsupported_patterns": early_unsupported,
            "contract_files": [],
            "contract_status": BLOCKED if expected_contract else UNKNOWN,
            "expected_contract": expected_contract,
            "service_identity_constants": _service_identity(repo_root, service_dir, prod_texts),
            "unused_authorization_functions": [],
            "resolver_evidence": _resolver_evidence(repo_root, prod_texts, []),
            "host_test_files": [],
        }
    # Build call graph and all service calls.
    reverse_edges: dict[str, list[tuple[str, int]]] = defaultdict(list)
    all_calls_by_name: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for name, fn in funcs.items():
        for call in _extract_calls(fn):
            if call["name"] in funcs:
                reverse_edges[call["name"]].append((name, call["line"]))
            all_calls_by_name[name].append(call)
    # Authz descriptor tables.
    desc_by_symbol = _parse_authz_descriptors(repo_root, prod_files)
    # Locate operations from dispatchers.
    raw_operations: dict[str, dict[str, Any]] = {}
    unsupported: list[dict[str, Any]] = []
    all_dispatcher_symbols: set[str] = set()
    switch_symbols_by_dispatcher: dict[str, list[str]] = {}
    for dispatcher in dispatcher_fns:
        symbols_here: list[str] = []
        for sw in _extract_switches(dispatcher):
            if "opcode" not in sw["expr"]:
                continue
            for case in sw["cases"]:
                label = case["label"]
                numeric_opcode = None
                if not re.match(r"^[A-Za-z_]\w*$", label):
                    # Numeric literal case label.
                    lit = re.match(r"^\(?\s*(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*\)?$", label)
                    if not lit:
                        unsupported.append({
                            "kind": "unsupported_case_label",
                            "service": service_name,
                            "dispatcher": dispatcher.name,
                            "file": dispatcher.file,
                            "line": case["label_line"],
                            "label": label,
                            "status": REVIEW_REQUIRED,
                        })
                        continue
                    numeric_opcode = int(lit.group(1), 0)
                    sym_key = f"NUMERIC_OPCODE_{numeric_opcode}"
                else:
                    sym_key = label
                symbols_here.append(sym_key)
                all_dispatcher_symbols.add(sym_key)
                entry = raw_operations.setdefault(sym_key, {
                    "symbol": sym_key,
                    "numeric_opcode": numeric_opcode,
                    "raw_label": label,
                    "dispatchers": [],
                    "cases": [],
                })
                if numeric_opcode is not None:
                    entry["numeric_opcode"] = numeric_opcode
                if dispatcher.name not in [d["name"] for d in entry["dispatchers"]]:
                    entry["dispatchers"].append({"name": dispatcher.name, "file": dispatcher.file, "line": dispatcher.start_line})
                entry["cases"].append({
                    "function": dispatcher,
                    "line": case["label_line"],
                    "offset": case["label_offset"],
                    "body": case["body"],
                    "body_start": case["body_offset_start"],
                    "body_end": case["body_offset_end"],
                })
        for branch in _extract_opcode_if_branches(dispatcher):
            for sym in branch["symbols"]:
                if not branch["negated"]:
                    symbols_here.append(sym)
                    all_dispatcher_symbols.add(sym)
                    entry = raw_operations.setdefault(sym, {
                        "symbol": sym,
                        "dispatchers": [],
                        "cases": [],
                    })
                    if dispatcher.name not in [d["name"] for d in entry["dispatchers"]]:
                        entry["dispatchers"].append({"name": dispatcher.name, "file": dispatcher.file, "line": dispatcher.start_line})
                    entry["cases"].append({
                        "function": dispatcher,
                        "line": branch["line"],
                        "offset": dispatcher.body_start + branch["offset"],
                        "body": branch["body"],
                        "body_start": dispatcher.body_start + branch["start"],
                        "body_end": dispatcher.body_start + branch["end"],
                        "kind": "opcode_branch",
                    })
        switch_symbols_by_dispatcher[dispatcher.name] = sorted(set(symbols_here))
    # Detect unsupported indirect dispatch patterns in service files.
    for rel, clean in prod_texts:
        if any(fn.file == rel for fn in dispatcher_fns):
            pass
        for fn in per_file.get(rel, []):
            if fn.name in dispatch_set:
                continue
            calls = _extract_calls(fn)
            has_opcode = "opcode" in fn.body
            has_indirect_handler = any(
                c["indirect"] and any(tok in c["name"].lower() for tok in ("handler", "dispatch", "operation", "op"))
                for c in calls
            )
            has_table_dispatch = bool(re.search(r"\b(?:desc|entry|op_desc)\s*->\s*handler\s*\(", fn.body))
            if has_opcode and (has_indirect_handler or has_table_dispatch) and not _extract_switches(fn):
                # Check that this function is an IPC dispatch candidate, not a helper.
                if any(tok in fn.name.lower() for tok in ("dispatch", "handle", "request", "serve", "answer", "execute")):
                    unsupported.append({
                        "kind": "indirect_dispatch",
                        "service": service_name,
                        "function": fn.name,
                        "file": rel,
                        "line": fn.start_line,
                        "status": REVIEW_REQUIRED,
                        "reason": "opcode-driven dispatch through an indirect callback or descriptor table is not resolved by this analyzer",
                    })
            # Detect function-pointer handler variables called inside a switch case.
            if _extract_switches(fn) and any("opcode" in sw["expr"] for sw in _extract_switches(fn)):
                fp_vars = set(re.findall(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)\s*\(", fn.body))
                for call in calls:
                    if call["name"] in fp_vars and any(tok in call["name"].lower() for tok in ("handler", "dispatch", "fn", "callback")):
                        unsupported.append({
                            "kind": "indirect_handler_call",
                            "service": service_name,
                            "function": fn.name,
                            "file": rel,
                            "line": call["line"],
                            "status": REVIEW_REQUIRED,
                        })
    # Additional contract-only operations from enum blocks that contain a dispatched symbol.
    contract_only: list[SymbolDef] = []
    if not raw_operations and expected_contract and not (repo_root / expected_contract).exists():
        # Keep service record with blocked contract status.
        pass
    seen_enum_keys: set[str] = set()
    for sym in sorted(all_dispatcher_symbols):
        sd = symbols_index.get(sym)
        if sd is None or sd.enum_name is None and sd.kind != "enum":
            continue
        for key, members in enum_blocks.items():
            if sym not in {m.name for m in members}:
                continue
            if key in seen_enum_keys:
                continue
            seen_enum_keys.add(key)
            prefix = sym.split("_OP_")[0] + "_OP_" if "_OP_" in sym else ""
            for member in members:
                mname = member.name
                if mname in raw_operations:
                    continue
                if any(bad in mname.upper() for bad in ("_INVALID", "_NONE", "_UNKNOWN", "_MAX", "_COUNT")):
                    continue
                if prefix and not mname.startswith(prefix):
                    continue
                if member.value == 0:
                    continue
                contract_only.append(member)
    # Build operation records.
    operations: list[dict[str, Any]] = []
    findings: list[dict[str, Any]] = []
    duplicate_map: dict[tuple[str, int], list[dict[str, Any]]] = defaultdict(list)
    all_symbol_names = sorted(set(raw_operations) | {s.name for s in contract_only})
    test_refs = _parse_test_references(repo_root, service_name, service_dir, all_symbol_names, all_c_files)
    # Cache test refs for service-level.
    if service_test_cache is not None:
        service_test_cache[service_name] = test_refs
    resolver = _resolver_evidence(repo_root, prod_texts, test_refs)
    # Unused authorization functions (production token occurrence <= 1).
    unused_auth: list[dict[str, Any]] = []
    prod_clean_blob = "\n".join(text for _rel, text in prod_texts)
    for name, fn in sorted(funcs.items()):
        looks_auth = _auth_like(name) or any(
            _auth_like(c["name"]) or c["name"] in ("bharat_service_dispatch_authorize", "bharat_cap_validate")
            for c in _extract_calls(fn)
        )
        if not looks_auth:
            continue
        # Skip very small helper wrappers unless name is authorization-like.
        occurrences = len(re.findall(r"\b" + re.escape(name) + r"\b", prod_clean_blob))
        if occurrences <= 1:
            unused_auth.append({
                "function": name,
                "file": fn.file,
                "line": fn.start_line,
                "status": REVIEW_REQUIRED,
                "reason": "authorization-related function is defined but not referenced in production service source",
            })
    if unused_auth:
        for item in unused_auth:
            findings.append({
                "code": "UNUSED_AUTHORIZATION_FUNCTION",
                "service": service_name,
                "file": item["file"],
                "line": item["line"],
                "status": REVIEW_REQUIRED,
                "detail": f"authorization function {item['function']} exists but is not referenced by production dispatch code",
            })
    # Service-level expected contract file existence.
    contract_files = _service_contract_info(repo_root, service_name, service_dir)
    if expected_contract and (repo_root / expected_contract).exists():
        if expected_contract not in contract_files:
            contract_files.append(expected_contract)
    contract_files = sorted(set(contract_files))
    # If expected contract is missing but other headers not found, contract status blocked.
    missing_expected_contract = bool(expected_contract and not (repo_root / expected_contract).exists())
    # Extract all raw op sections.
    for sym in sorted(raw_operations):
        entry = raw_operations[sym]
        dispatcher = entry["dispatchers"][0]
        dispatcher_fn = funcs.get(dispatcher["name"])
        if dispatcher_fn is None:
            continue
        # Operation-specific calls and shared dispatcher calls.
        call_set: list[dict[str, Any]] = []
        for c in _dispatcher_calls_for_symbol(dispatcher_fn, sym, all_symbol_names):
            call_set.append(c)
        # Handler selection from calls in operation-specific case/branch scopes.
        specific_calls = [c for c in call_set if c.get("scope") in ("case", "opcode_branch")]
        # Additional opcode-if branch bodies are case calls already included.
        handler_call = _select_handler(sym, specific_calls, all_calls_by_name)
        handler_name = handler_call["name"] if handler_call else None
        # Forward tracing from handler and operation-specific calls; plus shared dispatcher calls.
        seed_names: list[str] = []
        if handler_name and handler_name in funcs:
            seed_names.append(handler_name)
        for c in call_set:
            if c["name"] in funcs and c["name"] not in seed_names and c["name"] != dispatcher_fn.name:
                if c.get("scope") == "shared_dispatcher" or c.get("scope") in ("case", "opcode_branch"):
                    seed_names.append(c["name"])
        forward = _bounded_forward_trace(seed_names, funcs, max_depth=3)
        upstream = _bounded_upstream_trace(dispatcher_fn.name, reverse_edges, funcs, max_depth=3)
        # Path functions for evidence scanning (exclude dispatcher full body except recv search).
        # Upstream callers are used only for envelope consumption and sender provenance;
        # rights/capability tokens in setup code outside the dispatch path are not mixed in.
        path_functions: list[tuple[FunctionDef, str]] = []
        for item in forward:
            path_functions.append((item["function"], f"forward:{item['via']}"))
        upstream_context_functions: list[tuple[FunctionDef, str]] = []
        upstream_seed_names: list[str] = []
        for item in upstream:
            if item["function"].name != dispatcher_fn.name:
                upstream_context_functions.append((item["function"], "upstream"))
                upstream_seed_names.append(item["function"].name)
                for call in _extract_calls(item["function"]):
                    if call["name"] in funcs and call["name"] != dispatcher_fn.name:
                        upstream_seed_names.append(call["name"])
        for item in _bounded_forward_trace(sorted(set(upstream_seed_names)), funcs, max_depth=1):
            upstream_context_functions.append((item["function"], f"upstream_helper:{item['via']}"))
        upstream_context_text = "\n".join(fn.body for fn, _scope in upstream_context_functions)
        # Operation-specific case text.
        case_text_parts: list[str] = []
        for c in call_set:
            if c.get("scope") in ("case", "opcode_branch"):
                # Get body of the case containing the call.
                pass
        case_bodies = _case_bodies_for_symbol(dispatcher_fn, sym)
        for cb in case_bodies:
            case_text_parts.append(cb["body"])
        specific_text = "\n".join(case_text_parts + [fn.body for fn, _scope in path_functions])
        # Auth calls: direct calls in dispatcher assigned to op or shared, plus calls in path functions.
        auth_call_details: list[dict[str, Any]] = []
        indirect_auth = False
        conditional_auth = False
        conditional_cond = ""
        canonical_indirect = False
        dispatcher_opcode_branch_present = bool(_extract_opcode_if_branches(dispatcher_fn))
        for call in call_set:
            if _auth_like(call["name"]) or call["name"] in ("bharat_service_dispatch_authorize", "bharat_cap_validate"):
                is_indirect = bool(call["indirect"])
                is_cond, cond = _call_conditional(dispatcher_fn, call["offset"])
                if call.get("scope") == "shared_dispatcher" and dispatcher_opcode_branch_present:
                    # Shared call in a dispatcher with opcode branches is ambiguous unless
                    # it is a common prologue check helper; mark review-required.
                    is_cond = True
                    cond = "shared dispatcher call with opcode-specific branches"
                detail = {
                    "call": call["name"],
                    "function": call["function"],
                    "file": call["file"],
                    "line": call["line"],
                    "scope": call.get("scope", "case"),
                    "indirect": is_indirect,
                    "conditional": is_cond,
                    "condition": cond,
                    "call_text": call["text"][:240],
                }
                auth_call_details.append(detail)
                indirect_auth = indirect_auth or is_indirect
                conditional_auth = conditional_auth or is_cond
                if is_cond and cond:
                    conditional_cond = cond
                if call["name"] in ("bharat_cap_validate", "bharat_service_dispatch_authorize") and canonical_utils:
                    canonical_indirect = True
        for fn, scope in path_functions:
            for call in _extract_calls(fn):
                if _auth_like(call["name"]) or call["name"] in ("bharat_service_dispatch_authorize", "bharat_cap_validate"):
                    is_cond, cond = _call_conditional(fn, call["offset"])
                    detail = {
                        "call": call["name"],
                        "function": fn.name,
                        "file": fn.file,
                        "line": call["line"],
                        "scope": f"helper:{scope}",
                        "indirect": bool(call["indirect"]),
                        "conditional": is_cond,
                        "condition": cond,
                        "call_text": call["text"][:240],
                    }
                    # Avoid duplicate records of same call.
                    if not any(d["file"] == detail["file"] and d["line"] == detail["line"] and d["call"] == detail["call"]
                               for d in auth_call_details):
                        auth_call_details.append(detail)
                    indirect_auth = indirect_auth or bool(call["indirect"])
                    conditional_auth = conditional_auth or is_cond
                    if is_cond and cond and not conditional_cond:
                        conditional_cond = cond
                    if call["name"] in ("bharat_cap_validate", "bharat_service_dispatch_authorize") and canonical_utils:
                        canonical_indirect = True
        if canonical_indirect:
            indirect_auth = True
        # Inline authority envelope checks in path functions (e.g. vm_manager).
        inline_auth_refs: list[dict[str, Any]] = []
        for fn, scope in path_functions:
            for m in re.finditer(r"if\s*\(([^)]*(?:authority_cap|authority_object_type|valid_fields)[^)]*)\)", fn.body):
                cond = re.sub(r"\s+", " ", m.group(1)).strip()
                if _validation_or_opcode_condition(cond):
                    continue
                inline_auth_refs.append({
                    "function": fn.name,
                    "file": fn.file,
                    "line": fn.start_line + _line_at(fn.body, m.start()) - 1,
                    "scope": f"helper:{scope}",
                    "condition": cond,
                    "indirect": False,
                    "conditional": False,
                })
        # Also inspect operation-specific case bodies for inline checks.
        for cb in case_bodies:
            for m in re.finditer(r"if\s*\(([^)]*(?:authority_cap|authority_object_type|valid_fields)[^)]*)\)", cb["body"]):
                inline_auth_refs.append({
                    "function": dispatcher_fn.name,
                    "file": dispatcher_fn.file,
                    "line": cb["line"],
                    "scope": cb["kind"],
                    "condition": re.sub(r"\s+", " ", m.group(1)).strip(),
                    "indirect": False,
                    "conditional": False,
                })
        # Envelope consumption.
        envelope_refs: list[dict[str, Any]] = []
        all_path_fns = [dispatcher_fn] + [fn for fn, _ in path_functions] + [fn for fn, _ in upstream_context_functions]
        seen_env: set[tuple[str, int]] = set()
        for fn in all_path_fns:
            for call in _extract_calls(fn):
                if call["name"] in ("bharat_ipc_recv_envelope_ex", "bharat_ipc_answer_and_recv", "bharat_ipc_recv_envelope"):
                    key = (fn.file, call["line"])
                    if key not in seen_env:
                        seen_env.add(key)
                        envelope_refs.append({"function": fn.name, "file": fn.file, "line": call["line"], "call": call["name"]})
        # Sender provenance.
        prov_tokens = ["sender_pid", "sender_process_object_id", "sender_cspace_id", "sender_owner_core",
                       "BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT", "BH_IPC_ENVELOPE_F_SENDER_PID", "authenticated_pid"]
        prov_found = _has_any(specific_text + "\n" + upstream_context_text, prov_tokens)
        # For dispatcher branch call args (e.g. env.sender_pid passed in call).
        for c in call_set:
            if c.get("scope") in ("case", "opcode_branch") and any(tok in c.get("text", "") for tok in prov_tokens):
                if c["text"] not in prov_found:
                    prov_found.append(c["text"])
        # Capability type requirements and rights. Restrict token matches to lines
        # that also mention an authorization concept so allocation/setup rights are
        # not misreported as required authorization rights.
        auth_context = r"cap_validate|authz|authori[sz]|required_right|required_scope|object_type|authority_object_type|authority_type|BH_IPC_AUTHORITY_TYPE_|service_dispatch_authorize|capability|rights"
        cap_type_tokens = ["BHARAT_CAP_OBJ_", "BH_CAP_OBJ_", "BH_IPC_AUTHORITY_TYPE_"]
        cap_types = _has_any_context(specific_text, cap_type_tokens, auth_context)
        # Scope / rights tokens in path + descriptors.
        rights_tokens = ["BHARAT_CAP_RIGHT_", "BH_CAP_RIGHT_", "NETSTACK_RIGHT_", "CAN_RIGHT_"]
        rights_found = _has_any_context(specific_text, rights_tokens, auth_context)
        for detail in auth_call_details:
            if detail["call"] != KERNEL_OBJECT_CHECK:
                continue
            # The same object has the same type, and the call names the rights
            if KERNEL_OBJECT_CHECK not in cap_types:
                cap_types.append(KERNEL_OBJECT_CHECK)
            for right in re.findall(r"\bBH_CAP_RIGHT_\w+", detail["call_text"]):
                if right not in rights_found:
                    rights_found.append(right)
        scope_tokens = ["BHARAT_CAP_SCOPE_", "BH_CAP_SCOPE_", "required_scope", ".scope"]
        scope_found = _has_any_context(specific_text, scope_tokens, auth_context)
        desc_entries = desc_by_symbol.get(sym, [])
        desc_linked = False
        linked_desc: list[dict[str, Any]] = []
        for desc in desc_entries:
            table_name = desc["table"]
            # Linked if an auth call in path passes this table name.
            if any(table_name in d.get("call_text", "") for d in auth_call_details) or any(
                table_name in fn.body for fn, _ in path_functions
            ):
                desc_linked = True
                linked_desc.append(desc)
                if desc.get("required_rights"):
                    rights_found.append(desc["required_rights"])
                if desc.get("object_type"):
                    cap_types.append(desc["object_type"])
                if desc.get("required_feature_cap"):
                    cap_types.append(desc["required_feature_cap"])
                scope_found.append("canonical_service_dispatch_scope")
        # Canonical service dispatch authorization helper uses descriptor fields and a scope.
        if any(d["call"] == "bharat_service_dispatch_authorize" for d in auth_call_details):
            if canonical_utils:
                if linked_desc or rights_found:
                    if not rights_found:
                        rights_found.append("canonical_service_dispatch_authorize")
                    if not scope_found:
                        scope_found.append("canonical_service_dispatch_authorize")
                if not cap_types and linked_desc:
                    cap_types.append("canonical_service_dispatch_authorize")
        # Ownership tokens.
        owner_tokens = ["owns_space", "owner_process", "owner_process_id", "owner_principal_id",
                        "caller_owner_id", "bh_user_handle_lookup", "find_instance", "belongs_to",
                        "principal", "client_alive", "process_id !=", "process_id =="]
        ownership_found = _has_any(specific_text, owner_tokens)
        # Revocation / liveness tokens.
        rev_tokens = ["BHARAT_CAP_STALE", "BHARAT_CAP_REVOKED", "check_generation", "generation",
                      "check_endpoint_owner", "is_stale", "client_alive", "revoke", "g_force_stale"]
        rev_found = _has_any(specific_text, rev_tokens)
        if any(d["call"] in ("bharat_cap_validate", "bharat_service_dispatch_authorize") for d in auth_call_details) and canonical_utils:
            if not rev_found:
                rev_found.append("canonical_cap_validate_status")
        if any(d["call"] == KERNEL_OBJECT_CHECK for d in auth_call_details) and not rev_found:
            rev_found.append("kernel_same_object")
        # Fail-closed pattern.
        fail_closed_refs: list[dict[str, Any]] = []
        for fn, _scope in path_functions:
            for m in re.finditer(r"if\s*\(([^)]*(?:auth|cap)[^)]*!=\s*[^)]+)\)", fn.body):
                tail = fn.body[m.end():m.end() + 350]
                if re.search(r"\breturn\b", tail):
                    fail_closed_refs.append({
                        "function": fn.name,
                        "file": fn.file,
                        "line": fn.start_line + _line_at(fn.body, m.start()) - 1,
                        "condition": re.sub(r"\s+", " ", m.group(1)).strip(),
                    })
        for cb in case_bodies:
            for m in re.finditer(r"if\s*\(([^)]*(?:auth|cap)[^)]*!=\s*[^)]+)\)", cb["body"]):
                tail = cb["body"][m.end():m.end() + 350]
                if re.search(r"\breturn\b", tail):
                    fail_closed_refs.append({
                        "function": dispatcher_fn.name,
                        "file": dispatcher_fn.file,
                        "line": cb["line"],
                        "condition": re.sub(r"\s+", " ", m.group(1)).strip(),
                    })
        # Resolve local default/fallback authorization callbacks referenced by a function pointer.
        extra_path_functions: list[tuple[FunctionDef, str]] = []
        for fn, _scope in list(path_functions):
            for name in sorted(funcs):
                if name == fn.name:
                    continue
                if not (name.startswith("default_") and "authorize" in name):
                    continue
                if re.search(r"\b" + re.escape(name) + r"\b", fn.body):
                    extra_path_functions.append((funcs[name], f"indirect_default:{fn.name}"))
        if extra_path_functions:
            path_functions.extend(extra_path_functions)
            extra_text = "\n".join(fn.body for fn, _ in extra_path_functions)
            specific_text += "\n" + extra_text
            for tok in _has_any(extra_text, cap_type_tokens):
                if tok not in cap_types:
                    cap_types.append(tok)
            for tok in _has_any(extra_text, rights_tokens):
                if tok not in rights_found:
                    rights_found.append(tok)
            for tok in _has_any(extra_text, scope_tokens):
                if tok not in scope_found:
                    scope_found.append(tok)
            for tok in _has_any(extra_text, prov_tokens):
                if tok not in prov_found:
                    prov_found.append(tok)
            for tok in _has_any(extra_text, owner_tokens):
                if tok not in ownership_found:
                    ownership_found.append(tok)
            for tok in _has_any(extra_text, rev_tokens):
                if tok not in rev_found:
                    rev_found.append(tok)
            for fn, _scope in extra_path_functions:
                for m in re.finditer(r"if\s*\(([^)]*(?:auth|cap|env)[^)]*)\)", fn.body):
                    tail = fn.body[m.end():m.end() + 350]
                    if re.search(r"\breturn\b", tail) and re.search(r"ERR_PERM|ERR_INVALID|ERR_UNSUPPORTED", tail):
                        fail_closed_refs.append({
                            "function": fn.name,
                            "file": fn.file,
                            "line": fn.start_line + _line_at(fn.body, m.start()) - 1,
                            "condition": re.sub(r"\s+", " ", m.group(1)).strip(),
                        })
        # Reply vs resource authority.
        reply_used_as_authority = False
        reply_authority_details: list[str] = []
        combined_text = specific_text + "\n" + dispatcher_fn.body
        for line in combined_text.splitlines():
            if "reply_send_cap" in line and re.search(r"(?:authoriz|authz|cap_validate|auth_status|auth_fn)", line, re.I):
                if not re.search(r"never use|not use", line, re.I):
                    reply_used_as_authority = True
                    reply_authority_details.append(line.strip()[:200])
        has_authority_cap = "authority_cap" in combined_text
        has_reply_send_cap = "reply_send_cap" in combined_text
        if reply_used_as_authority:
            reply_sep_status = REVIEW_REQUIRED
        elif has_authority_cap and has_reply_send_cap:
            reply_sep_status = EVIDENCE_FOUND
        else:
            reply_sep_status = UNKNOWN
        # Opcode resolution.
        sym_info = symbols_index.get(sym)
        numeric_opcode = entry.get("numeric_opcode")
        opcode = numeric_opcode if numeric_opcode is not None else (sym_info.value if sym_info else None)
        opcode_resolution_status = "RESOLVED_NUMERIC" if numeric_opcode is not None else ("RESOLVED" if opcode is not None else "UNRESOLVED")
        contract_files_for_op: list[str] = []
        contract_line = None
        if sym_info:
            contract_files_for_op.append(sym_info.file)
            contract_line = sym_info.line
        # BIDL match via service id numeric or service name.
        bidl_matches: list[dict[str, Any]] = []
        service_id_constants = _service_identity(repo_root, service_dir, prod_texts)
        numeric_service_ids = []
        for const in service_id_constants:
            ci = symbols_index.get(const)
            if ci and ci.value is not None and ci.value < 1000:
                numeric_service_ids.append(ci.value)
        for bidl in bidl_index.values():
            if bidl["service_id"] in numeric_service_ids or _normalize_name(bidl["service_name"]) in _normalize_name(service_name):
                op_name_norm = _normalize_name(sym.split("_OP_")[-1] if "_OP_" in sym else sym)
                for rpc in bidl["rpc"]:
                    if _normalize_name(rpc["name"]) == op_name_norm:
                        bidl_matches.append({
                            "file": bidl["file"],
                            "line": rpc["line"],
                            "service": bidl["service_name"],
                            "rpc": rpc["name"],
                        })
                        if bidl["file"] not in contract_files_for_op:
                            contract_files_for_op.append(bidl["file"])
        contract_status = EVIDENCE_FOUND if (sym_info or bidl_matches) else (BLOCKED if missing_expected_contract or not contract_files else UNKNOWN)
        # Namespace: service + contract header stem (keeps distinct interfaces separate).
        if sym_info and sym_info.kind == "enum":
            header_stem = Path(sym_info.file).stem
            namespace = f"{service_name}/{header_stem}"
        elif sym_info:
            namespace = f"{service_name}/{Path(sym_info.file).stem}"
        else:
            namespace = f"{service_name}/unresolved"
        # Indirect callback inside an authorization helper makes the mechanism review-required.
        for fn, _scope in path_functions:
            if _auth_like(fn.name) or "authorize" in fn.name.lower():
                if any(call["indirect"] for call in _extract_calls(fn)):
                    indirect_auth = True
        mechanism_kinds: list[str] = []
        if auth_call_details:
            mechanism_kinds.append("authorization_call")
        if inline_auth_refs:
            mechanism_kinds.append("inline_capability_or_envelope_check")
        if ownership_found:
            mechanism_kinds.append("resource_ownership_check")
        if prov_found:
            mechanism_kinds.append("sender_provenance_check")
        has_auth = bool(mechanism_kinds)
        # Status classification.
        if policy_exempt := next(
            (e for e in policy.get("documented_public_operations", [])
             if e.get("service") == service_name and e.get("operation_symbol") == sym), None
        ):
            mechanism_status = DOCUMENTED_EXEMPTION
            manual_review = DOCUMENTED_EXEMPTION
        else:
            manual_review = REVIEW_REQUIRED
            if not has_auth:
                mechanism_status = UNKNOWN
            elif reply_used_as_authority or conditional_auth or indirect_auth:
                mechanism_status = REVIEW_REQUIRED
            elif not auth_call_details and not inline_auth_refs:
                # Ownership or provenance alone is evidence, but not a capability
                # validation call; it requires manual review.
                mechanism_status = REVIEW_REQUIRED
            else:
                mechanism_status = EVIDENCE_FOUND
        # Authorization contract status.
        if linked_desc or (rights_found and cap_types):
            auth_contract_status = EVIDENCE_FOUND
        elif desc_entries:
            auth_contract_status = REVIEW_REQUIRED
        elif has_auth and (rights_found or cap_types):
            auth_contract_status = REVIEW_REQUIRED if not cap_types else EVIDENCE_FOUND
        else:
            auth_contract_status = UNKNOWN
        # Findings.
        if opcode is None:
            findings.append({
                "code": "UNRESOLVED_OPCODE",
                "service": service_name,
                "operation_symbol": sym,
                "file": dispatcher["file"],
                "line": dispatcher["line"],
                "status": REVIEW_REQUIRED,
                "detail": "opcode symbol was not resolved from a checked-in contract header or macro",
            })
        if handler_name is None:
            findings.append({
                "code": "MISSING_OPERATION_HANDLER",
                "service": service_name,
                "operation_symbol": sym,
                "file": dispatcher["file"],
                "line": dispatcher["line"],
                "status": REVIEW_REQUIRED,
                "detail": "dispatch case has no statically resolved handler call",
            })
        if desc_entries and not desc_linked:
            findings.append({
                "code": "AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH",
                "service": service_name,
                "operation_symbol": sym,
                "file": desc_entries[0]["file"],
                "line": desc_entries[0]["line"],
                "status": REVIEW_REQUIRED,
                "detail": "an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path",
            })
        if reply_used_as_authority:
            findings.append({
                "code": "REPLY_CAP_USED_AS_AUTHORITY",
                "service": service_name,
                "operation_symbol": sym,
                "status": REVIEW_REQUIRED,
                "detail": "reply capability is referenced in an authorization expression; review for reply/resource authority separation",
            })
        if missing_expected_contract:
            findings.append({
                "code": "MISSING_CONTRACT_FILE",
                "service": service_name,
                "operation_symbol": sym,
                "file": expected_contract,
                "status": BLOCKED,
                "detail": f"expected contract file {expected_contract} is missing",
            })
        # Host test identified.
        matched_test_refs = []
        for ref in test_refs:
            if sym in ref.get("symbols", []):
                matched_test_refs.append(ref)
        host_test_status = EVIDENCE_FOUND if matched_test_refs else UNKNOWN
        production_entry = bool(dispatcher.get("file"))
        usage_scope = "production_and_host_fixture" if matched_test_refs else "production_only"
        record = {
            "service": service_name,
            "service_identity": service_id_constants[0] if service_id_constants else service_name,
            "service_identity_constants": service_id_constants,
            "architecture": "all",
            "abi_namespace": "bharat-ipc-contract-v1",
            "protocol": namespace,
            "namespace": namespace,
            "contract_name": Path(sym_info.file).name if sym_info else None,
            "contract_file": sym_info.file if sym_info else (contract_files[0] if contract_files else None),
            "contract_declaration": {
                "status": contract_status,
                "path": sym_info.file if sym_info else (contract_files[0] if contract_files else None),
                "line": contract_line,
                "kind": sym_info.kind if sym_info else None,
                "bidl_matches": bidl_matches,
            },
            "operation_symbol": sym,
            "operation_name": sym.split("_OP_")[-1] if "_OP_" in sym else sym,
            "opcode": opcode,
            "opcode_resolution_status": opcode_resolution_status,
            "dispatcher": dispatcher["name"],
            "dispatcher_file": dispatcher["file"],
            "dispatcher_line": dispatcher["line"],
            "handler": handler_name,
            "handler_file": handler_call["file"] if handler_call else None,
            "handler_line": handler_call["line"] if handler_call else None,
            "source_file": dispatcher["file"],
            "source_line": entry["cases"][0]["line"],
            "guards": funcs[dispatcher["name"]].guards if dispatcher["name"] in funcs else [],
            "build_feature_condition": None,
            "production_entry_point": production_entry,
            "host_test_reference": bool(matched_test_refs),
            "usage_scope": usage_scope,
            "identity_provenance": "source_scan",
            "registration_status": "EVIDENCE_FOUND",
            "operation_registered": {
                "status": EVIDENCE_FOUND,
                "source": {"file": dispatcher["file"], "line": entry["cases"][0]["line"]},
            },
            "evidence": {
                "operation_registered": EVIDENCE_FOUND,
                "authenticated_receive_envelope": {
                    "status": EVIDENCE_FOUND if envelope_refs else UNKNOWN,
                    "references": envelope_refs,
                },
                "sender_identity_provenance": {
                    "status": EVIDENCE_FOUND if prov_found else UNKNOWN,
                    "details": prov_found,
                },
                "authorization_mechanism_found": {
                    "status": mechanism_status,
                    "calls": auth_call_details,
                    "inline_checks": inline_auth_refs,
                    "indirect_call_evidence": indirect_auth,
                    "conditional_control_flow": conditional_auth,
                    "conditional_condition": conditional_cond,
                    "mechanism_kinds": mechanism_kinds,
                    "note": "A call or text match is static evidence only. It does not establish complete authorization correctness.",
                },
                "authorization_contract": {
                    "status": auth_contract_status,
                    "linked_descriptor": linked_desc,
                    "unlinked_descriptor": desc_entries if not desc_linked else [],
                    "contract_declaration": {
                        "status": contract_status,
                        "path": sym_info.file if sym_info else (contract_files[0] if contract_files else None),
                        "line": contract_line,
                    },
                },
                "capability_validation": {
                    "status": EVIDENCE_FOUND if (auth_call_details or inline_auth_refs) else UNKNOWN,
                    "references": [d for d in auth_call_details] + inline_auth_refs,
                },
                "capability_type_requirements": {
                    "status": EVIDENCE_FOUND if cap_types else UNKNOWN,
                    "details": cap_types,
                },
                "required_rights": {
                    "status": EVIDENCE_FOUND if rights_found else UNKNOWN,
                    "details": rights_found,
                },
                "scope_checks": {
                    "status": EVIDENCE_FOUND if scope_found else UNKNOWN,
                    "details": scope_found,
                },
                "resource_ownership": {
                    "status": EVIDENCE_FOUND if ownership_found else UNKNOWN,
                    "details": ownership_found,
                },
                "revocation_or_liveness": {
                    "status": EVIDENCE_FOUND if rev_found else UNKNOWN,
                    "details": rev_found,
                },
                "fail_closed_error_handling": {
                    "status": EVIDENCE_FOUND if fail_closed_refs else UNKNOWN,
                    "references": fail_closed_refs,
                },
                "reply_vs_resource_authority": {
                    "status": reply_sep_status,
                    "authority_cap_field_present": has_authority_cap,
                    "reply_send_cap_field_present": has_reply_send_cap,
                    "reply_cap_used_as_authority": reply_used_as_authority,
                    "details": reply_authority_details,
                },
                "production_resolver": resolver,
                "host_test_identified": {
                    "status": host_test_status,
                    "references": matched_test_refs,
                },
                "guest_execution_evidence": {"status": NOT_RUN},
                "hardware_execution_evidence": {"status": NOT_RUN},
                "manual_review_requirement": {
                    "status": manual_review,
                    "exemption": policy_exempt,
                    "reason": "static source analysis only; manual security review is required"
                              if manual_review != DOCUMENTED_EXEMPTION
                              else "documented policy exemption; verify authority document still applies",
                },
            },
            "manual_review_requirement": manual_review,
            "documented_public_operation": bool(policy_exempt),
            "documented_exemption": policy_exempt,
            "test_evidence": {"status": host_test_status, "references": matched_test_refs},
            "guest_execution_evidence": NOT_RUN,
            "hardware_execution_evidence": NOT_RUN,
            "authorization_status": mechanism_status,
            "authorization_call_evidence": auth_call_details,
            "authorization_contract_status": auth_contract_status,
            "resolver_status": resolver["status"],
        }
        operations.append(record)
        namespace = record["namespace"]
        if opcode is not None:
            duplicate_map[(namespace, opcode)].append(record)
    # Contract-only operations.
    seen_contract_only: set[str] = set()
    for sd in sorted(contract_only, key=lambda s: (s.file, s.line, s.name)):
        if sd.name in raw_operations or sd.name in seen_contract_only:
            continue
        seen_contract_only.add(sd.name)
        namespace = f"{service_name}/{Path(sd.file).stem}"
        policy_exempt = next(
            (e for e in policy.get("documented_public_operations", [])
             if e.get("service") == service_name and e.get("operation_symbol") == sd.name), None
        )
        record = {
            "service": service_name,
            "service_identity": _service_identity(repo_root, service_dir, prod_texts)[0] if _service_identity(repo_root, service_dir, prod_texts) else service_name,
            "architecture": "all",
            "abi_namespace": "bharat-ipc-contract-v1",
            "protocol": namespace,
            "namespace": namespace,
            "contract_name": Path(sd.file).name,
            "contract_file": sd.file,
            "contract_declaration": {"status": EVIDENCE_FOUND, "path": sd.file, "line": sd.line, "kind": sd.kind, "bidl_matches": []},
            "operation_symbol": sd.name,
            "operation_name": sd.name.split("_OP_")[-1] if "_OP_" in sd.name else sd.name,
            "opcode": sd.value,
            "opcode_resolution_status": "RESOLVED" if sd.value is not None else "UNRESOLVED",
            "dispatcher": None,
            "dispatcher_file": None,
            "dispatcher_line": None,
            "handler": None,
            "handler_file": None,
            "handler_line": None,
            "source_file": sd.file,
            "source_line": sd.line,
            "guards": [],
            "build_feature_condition": None,
            "production_entry_point": False,
            "host_test_reference": any(sd.name in ref.get("symbols", []) for ref in test_refs),
            "usage_scope": "contract_declared_not_dispatched",
            "identity_provenance": "contract_header",
            "registration_status": "CONTRACT_DECLARED_NOT_DISPATCHED",
            "operation_registered": {"status": UNKNOWN, "source": {"file": sd.file, "line": sd.line}},
            "evidence": {
                "operation_registered": UNKNOWN,
                "authenticated_receive_envelope": {"status": UNKNOWN, "references": []},
                "sender_identity_provenance": {"status": UNKNOWN, "details": []},
                "authorization_mechanism_found": {
                    "status": DOCUMENTED_EXEMPTION if policy_exempt else UNKNOWN,
                    "calls": [],
                    "inline_checks": [],
                    "indirect_call_evidence": False,
                    "conditional_control_flow": False,
                    "conditional_condition": "",
                    "note": "contract declares this opcode but no supported production dispatch case was found",
                },
                "authorization_contract": {"status": UNKNOWN, "linked_descriptor": desc_by_symbol.get(sd.name, []), "unlinked_descriptor": [], "contract_declaration": {"status": EVIDENCE_FOUND, "path": sd.file, "line": sd.line}},
                "capability_validation": {"status": UNKNOWN, "references": []},
                "capability_type_requirements": {"status": UNKNOWN, "details": []},
                "required_rights": {"status": UNKNOWN, "details": []},
                "scope_checks": {"status": UNKNOWN, "details": []},
                "resource_ownership": {"status": UNKNOWN, "details": []},
                "revocation_or_liveness": {"status": UNKNOWN, "details": []},
                "fail_closed_error_handling": {"status": UNKNOWN, "references": []},
                "reply_vs_resource_authority": {"status": UNKNOWN, "authority_cap_field_present": False, "reply_send_cap_field_present": False, "reply_cap_used_as_authority": False, "details": []},
                "production_resolver": resolver,
                "host_test_identified": {"status": EVIDENCE_FOUND if any(sd.name in ref.get("symbols", []) for ref in test_refs) else UNKNOWN, "references": [r for r in test_refs if sd.name in r.get("symbols", [])]},
                "guest_execution_evidence": {"status": NOT_RUN},
                "hardware_execution_evidence": {"status": NOT_RUN},
                "manual_review_requirement": {"status": DOCUMENTED_EXEMPTION if policy_exempt else REVIEW_REQUIRED, "exemption": policy_exempt, "reason": "contract-only operation" if not policy_exempt else "documented exemption"},
            },
            "manual_review_requirement": DOCUMENTED_EXEMPTION if policy_exempt else REVIEW_REQUIRED,
            "documented_public_operation": bool(policy_exempt),
            "documented_exemption": policy_exempt,
            "test_evidence": {"status": UNKNOWN, "references": []},
            "guest_execution_evidence": NOT_RUN,
            "hardware_execution_evidence": NOT_RUN,
            "authorization_status": DOCUMENTED_EXEMPTION if policy_exempt else UNKNOWN,
            "authorization_call_evidence": [],
            "authorization_contract_status": UNKNOWN,
            "resolver_status": resolver["status"],
        }
        operations.append(record)
        findings.append({
            "code": "CONTRACT_OPERATION_NOT_DISPATCHED",
            "service": service_name,
            "operation_symbol": sd.name,
            "file": sd.file,
            "line": sd.line,
            "status": REVIEW_REQUIRED,
            "detail": "contract header declares this opcode but no supported production dispatch case was found",
        })
    # Duplicate opcode detection within documented namespaces.
    duplicates: list[dict[str, Any]] = []
    for (namespace, opcode), recs in sorted(duplicate_map.items()):
        if len(recs) > 1:
            handlers = sorted({r["handler"] for r in recs if r["handler"]})
            dup = {
                "service": service_name,
                "namespace": namespace,
                "opcode": opcode,
                "operation_symbols": [r["operation_symbol"] for r in recs],
                "handlers": handlers,
                "conflicting_handlers": len(handlers) > 1,
                "status": REVIEW_REQUIRED,
                "registrations": [
                    {"symbol": r["operation_symbol"], "file": r["source_file"], "line": r["source_line"],
                     "handler": r["handler"]}
                    for r in recs
                ],
                "note": "Duplicate active opcode in one interface namespace. It is reported for human review and is not automatically a confirmed security regression.",
            }
            duplicates.append(dup)
            findings.append({
                "code": "DUPLICATE_OPCODE_IN_NAMESPACE",
                "service": service_name,
                "namespace": namespace,
                "opcode": opcode,
                "operation_symbol": ",".join(dup["operation_symbols"]),
                "file": recs[0]["source_file"],
                "line": recs[0]["source_line"],
                "status": REVIEW_REQUIRED,
                "detail": "multiple active operations use the same numeric opcode in one interface namespace",
            })
    contract_status_service = EVIDENCE_FOUND if contract_files and not missing_expected_contract else (BLOCKED if missing_expected_contract or not contract_files else UNKNOWN)
    if missing_expected_contract:
        findings.append({
            "code": "MISSING_CONTRACT_FILE",
            "service": service_name,
            "file": expected_contract,
            "status": BLOCKED,
            "detail": f"expected contract file {expected_contract} is missing",
        })
    for pattern in unsupported:
        findings.append({
            "code": "UNSUPPORTED_DISPATCH_PATTERN",
            "service": service_name,
            "file": pattern.get("file"),
            "line": pattern.get("line"),
            "status": REVIEW_REQUIRED,
            "detail": pattern.get("reason", pattern.get("kind")),
        })
    # Service-level resolver info from production service files only (tests separate).
    service_result = {
        "service": service_name,
        "display_name": display_name,
        "directory": service_dir.resolve().relative_to(repo_root.resolve()).as_posix(),
        "catalog_present": catalog_entry is not None,
        "catalog_entry": catalog_entry or {},
        "service_identity_constants": _service_identity(repo_root, service_dir, prod_texts),
        "dispatchers": [
            {"function": fn.name, "file": fn.file, "line": fn.start_line}
            for fn in sorted(dispatcher_fns, key=lambda f: (f.file, f.start_line, f.name))
        ],
        "contract_files": contract_files,
        "contract_status": contract_status_service,
        "expected_contract": expected_contract,
        "operations": sorted(operations, key=lambda r: (r["namespace"], r["opcode"] if r["opcode"] is not None else 10**12, r["operation_symbol"])),
        "operation_count": len(operations),
        "resolver_evidence": resolver,
        "unused_authorization_functions": sorted(unused_auth, key=lambda x: (x["file"], x["line"], x["function"])),
        "unsupported_patterns": sorted(unsupported, key=lambda x: (x.get("file") or "", x.get("line") or 0, x.get("kind"))),
        "findings": sorted(findings, key=lambda f: (f.get("code", ""), f.get("file") or "", f.get("line") or 0, f.get("operation_symbol", ""))),
        "host_test_files": sorted({r["file"] for r in test_refs}),
        "policy": policy,
    }
    return service_result


def _is_service_leaf(directory: Path) -> bool:
    if not directory.is_dir():
        return False
    if any(directory.glob("*.c")):
        return True
    src = directory / "src"
    if src.is_dir() and any(src.glob("*.c")):
        return True
    return False


def _discover_service_specs(repo_root: Path) -> list[dict[str, Any]]:
    specs: list[dict[str, Any]] = []
    found_dirs: dict[str, Path] = {}
    services_root = repo_root / "core/services"
    if services_root.exists():
        for candidate in sorted(p for p in services_root.rglob("*") if p.is_dir()):
            rel_parts = candidate.relative_to(services_root).parts
            if any(part in {"tests", "test", "common", "include", "legacy", "src"} for part in rel_parts):
                continue
            if not _is_service_leaf(candidate):
                continue
            base_name = candidate.name
            if len(rel_parts) == 1:
                name = base_name
            else:
                name = f"{rel_parts[0]}.{base_name}"
            # Prefer a top-level service directory over a nested duplicate with the same name.
            if name in found_dirs:
                continue
            found_dirs[name] = candidate
    for name, directory in sorted(found_dirs.items()):
        base_name = directory.name
        foundational_dir = None
        if base_name in FOUNDATIONAL_CONFIGS:
            foundational_dir = (repo_root / FOUNDATIONAL_CONFIGS[base_name]["directory"]).resolve()
        if base_name in FOUNDATIONAL_CONFIGS and foundational_dir == directory.resolve():
            cfg = FOUNDATIONAL_CONFIGS[base_name]
            specs.append({
                "name": base_name,
                "display_name": cfg["display_name"],
                "directory": directory,
                "dispatch_files": cfg["dispatch_files"],
                "dispatch_functions": cfg["dispatch_functions"],
                "primary_dispatcher": cfg.get("primary_dispatcher"),
                "entry_files": cfg["entry_files"],
                "expected_contract": cfg["expected_contract"],
            })
        else:
            specs.append({
                "name": name,
                "display_name": name.replace(".", " / "),
                "directory": directory,
                "dispatch_files": [],
                "dispatch_functions": [],
                "primary_dispatcher": None,
                "entry_files": [],
                "expected_contract": None,
            })
    return specs


def _auto_discover_dispatchers(repo_root: Path, service_dir: Path) -> tuple[list[str], list[str]]:
    dispatch_files: list[str] = []
    dispatch_functions: list[str] = []
    prod_files, _tests = _service_files(repo_root, service_dir)
    for path in prod_files:
        rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        raw = _read_text(path)
        funcs = extract_functions(raw, rel, raw)
        text = _strip_c_comments(raw)
        for name, fn in funcs.items():
            switches = [sw for sw in _extract_switches(fn) if "opcode" in sw["expr"]]
            branches = _extract_opcode_if_branches(fn)
            if switches or branches:
                # Prefer functions that look like dispatch entry points.
                low = name.lower()
                if any(tok in low for tok in ("handle", "dispatch", "poll", "serve", "loop", "answer", "request")):
                    dispatch_files.append(rel)
                    dispatch_functions.append(name)
                elif switches and any("handle" in c["label"].lower() for sw in switches for c in sw["cases"]):
                    dispatch_files.append(rel)
                    dispatch_functions.append(name)
        # Detect unsupported indirect dispatch entry points in otherwise undiscovered files.
        if not switches and re.search(r"\b(?:desc|entry|op_desc)\s*->\s*handler\s*\(", text):
            for name, fn in funcs.items():
                if "opcode" in fn.body and any(tok in name.lower() for tok in ("dispatch", "handle", "serve", "answer")):
                    dispatch_files.append(rel)
                    # No supported dispatcher functions; service analysis will emit unsupported pattern.
                    break
    return sorted(set(dispatch_files)), sorted(set(dispatch_functions))


def _source_revision(repo_root: Path) -> str:
    try:
        result = subprocess.run(
            ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
            capture_output=True, text=True, timeout=10, check=False,
        )
        if result.returncode == 0 and re.fullmatch(r"[0-9a-f]{40}", result.stdout.strip()):
            return result.stdout.strip()
    except OSError:
        pass
    return "UNAVAILABLE"


def build_inventory(repo_root: Path | str, service_filter: str | None = None) -> dict[str, Any]:
    root = Path(repo_root).resolve()
    if not root.exists():
        raise CoverageInputError(f"repository root does not exist: {root}")
    catalog_services, catalog_status = _parse_services_catalog(root)
    policy = _load_policy(root)
    symbols_index, enum_blocks, macros = _load_symbols(root)
    bidl_index = _parse_bidl(root)
    canonical_utils = _canonical_utility_info(root)
    maturity_status = _read_maturity(root)
    specs = _discover_service_specs(root)
    services: list[dict[str, Any]] = []
    for spec in specs:
        if service_filter and spec["name"] != service_filter:
            continue
        dispatch_files = list(spec["dispatch_files"])
        dispatch_functions = list(spec["dispatch_functions"])
        if not dispatch_functions:
            auto_files, auto_funcs = _auto_discover_dispatchers(root, spec["directory"])
            dispatch_files = auto_files
            dispatch_functions = auto_funcs
            if not dispatch_files and not auto_funcs:
                # Check if this directory has an unsupported indirect dispatch pattern.
                prod_files, _ = _service_files(root, spec["directory"])
                unsupported_found = False
                for path in prod_files:
                    raw = _read_text(path)
                    clean = _strip_c_comments(raw)
                    if re.search(r"\b(?:desc|entry|op_desc)\s*->\s*handler\s*\(", clean) and "opcode" in clean:
                        rel = path.resolve().relative_to(root.resolve()).as_posix()
                        dispatch_files = [rel]
                        unsupported_found = True
                        break
                if not unsupported_found:
                    continue
        result = _analyze_service(
            root,
            spec["name"],
            spec["display_name"],
            spec["directory"],
            dispatch_files,
            dispatch_functions,
            spec["entry_files"],
            spec["expected_contract"],
            catalog_services.get(spec["name"]),
            symbols_index,
            enum_blocks,
            macros,
            bidl_index,
            policy,
            canonical_utils,
        )
        # If primary dispatchers were absent but unsupported pattern present, attach explicit pattern.
        if result.get("status") == "NO_SUPPORTED_DISPATCH_PATTERN" and dispatch_files:
            result["status"] = "UNSUPPORTED_PATTERN_ONLY"
        services.append(result)
    # Filter out auto-discovered directories with no operations/unsupported patterns.
    services = [
        s for s in services
        if s.get("operations") or s.get("unsupported_patterns") or s["service"] in FOUNDATIONAL_SERVICES
        or (catalog_services.get(s["service"]) is not None and s.get("contract_status") == BLOCKED)
    ]
    services.sort(key=lambda s: s["service"])
    all_operations: list[dict[str, Any]] = []
    for service in services:
        all_operations.extend(service["operations"])
    all_operations.sort(key=lambda r: (r["service"], r["namespace"], r["opcode"] if r["opcode"] is not None else 10**12,
                                       r["operation_symbol"]))
    findings: list[dict[str, Any]] = []
    for service in services:
        findings.extend(service.get("findings", []))
    findings.sort(key=lambda f: (f.get("service") or "", f.get("code") or "", f.get("file") or "",
                                 f.get("line") or 0, f.get("operation_symbol") or ""))
    duplicates: list[dict[str, Any]] = []
    for service in services:
        # duplicates are recomputed from operation records at report level
        pass
    namespace_groups: dict[tuple[str, str, int], list[dict[str, Any]]] = defaultdict(list)
    for op in all_operations:
        if op["opcode"] is not None and op["registration_status"] == "EVIDENCE_FOUND":
            namespace_groups[(op["service"], op["namespace"], op["opcode"])].append(op)
    for (svc, ns, opcode), recs in sorted(namespace_groups.items()):
        if len(recs) > 1:
            handlers = sorted({r["handler"] for r in recs if r["handler"]})
            duplicates.append({
                "service": svc,
                "namespace": ns,
                "opcode": opcode,
                "operation_symbols": sorted(r["operation_symbol"] for r in recs),
                "handlers": handlers,
                "conflicting_handlers": len(handlers) > 1,
                "status": REVIEW_REQUIRED,
                "registrations": [
                    {"symbol": r["operation_symbol"], "file": r["source_file"], "line": r["source_line"],
                     "handler": r["handler"]}
                    for r in sorted(recs, key=lambda x: x["operation_symbol"])
                ],
                "note": "Duplicate active opcode in one interface namespace. It is reported for human review, not as a confirmed security regression.",
            })
    unresolved_paths: list[dict[str, Any]] = []
    for service in services:
        for pattern in service.get("unsupported_patterns", []):
            unresolved_paths.append({
                "service": service["service"],
                "kind": pattern.get("kind"),
                "file": pattern.get("file"),
                "line": pattern.get("line"),
                "function": pattern.get("function"),
                "status": REVIEW_REQUIRED,
                "detail": pattern.get("reason", "unsupported dispatch pattern requires manual review"),
            })
        for op in service.get("operations", []):
            if op["opcode_resolution_status"] == "UNRESOLVED":
                unresolved_paths.append({
                    "service": service["service"],
                    "kind": "unresolved_opcode",
                    "file": op["source_file"],
                    "line": op["source_line"],
                    "operation_symbol": op["operation_symbol"],
                    "status": REVIEW_REQUIRED,
                    "detail": "opcode symbol was not resolved",
                })
    unresolved_paths.sort(key=lambda x: (x.get("service") or "", x.get("kind") or "", x.get("file") or "", x.get("line") or 0))
    status_counts: dict[str, int] = defaultdict(int)
    for op in all_operations:
        status_counts[op["authorization_status"]] += 1
    summary = {
        "service_count": len(services),
        "operation_count": len(all_operations),
        "registered_operation_count": sum(1 for o in all_operations if o["registration_status"] == "EVIDENCE_FOUND"),
        "contract_only_operation_count": sum(1 for o in all_operations if o["registration_status"] == "CONTRACT_DECLARED_NOT_DISPATCHED"),
        "authorization_status_counts": dict(sorted(status_counts.items())),
        "manual_review_required_count": sum(1 for o in all_operations if o["manual_review_requirement"] == REVIEW_REQUIRED),
        "documented_public_operation_count": sum(1 for o in all_operations if o["documented_public_operation"]),
        "unresolved_opcode_count": sum(1 for o in all_operations if o["opcode"] is None),
        "missing_handler_count": sum(1 for o in all_operations if o["handler"] is None),
        "duplicate_opcode_count": len(duplicates),
        "unresolved_dispatch_path_count": len(unresolved_paths),
        "finding_count": len(findings),
        "guest_execution_evidence": NOT_RUN,
        "hardware_execution_evidence": NOT_RUN,
    }
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_NAME,
        "source_revision": _source_revision(root),
        "services_catalog": catalog_status,
        "implementation_maturity": maturity_status,
        "coverage_model_note": "Static evidence only. No operation is classified as verified secure. Manual review is required unless an accepted documented policy exemption is identified.",
        "summary": summary,
        "services": services,
        "operations": all_operations,
        "duplicate_opcodes": duplicates,
        "unresolved_dispatch_paths": unresolved_paths,
        "findings": findings,
        "policy": policy,
        "canonical_capability_utilities": canonical_utils,
        "limitations": [
            "Static source analysis does not prove runtime authorization correctness.",
            "Authorization helpers, callbacks and conditional control flow may be only partly resolved.",
            "Indirect dispatch through a function pointer or descriptor table is reported as REVIEW_REQUIRED and not expanded.",
            "A registered handler does not imply complete semantics or capability enforcement.",
            "Guest and hardware execution evidence remain NOT_RUN; no native build or emulator execution is performed.",
            "Public-operation exemptions are recognized only from an explicit policy file under interface/contracts with an existing authority document.",
        ],
    }


def _read_maturity(repo_root: Path) -> dict[str, Any]:
    path = repo_root / MATURITY_MANIFEST
    if not path.exists():
        return {"status": "NOT_FOUND", "path": MATURITY_MANIFEST}
    try:
        data = json.loads(_read_text(path))
    except json.JSONDecodeError as exc:
        raise CoverageInputError(f"malformed JSON in {MATURITY_MANIFEST}: {exc}") from exc
    if not isinstance(data, dict) or not isinstance(data.get("implementations"), list):
        raise CoverageInputError(f"malformed {MATURITY_MANIFEST}: missing implementations list")
    return {"status": "PRESENT", "path": MATURITY_MANIFEST, "implementations": len(data["implementations"])}


def _filter_report(report: dict[str, Any], service: str | None) -> dict[str, Any]:
    if not service:
        return report
    cloned = json.loads(json.dumps(report))
    cloned["services"] = [s for s in cloned["services"] if s["service"] == service]
    cloned["operations"] = [o for o in cloned["operations"] if o["service"] == service]
    cloned["duplicate_opcodes"] = [d for d in cloned["duplicate_opcodes"] if d.get("service") == service]
    cloned["unresolved_dispatch_paths"] = [p for p in cloned["unresolved_dispatch_paths"] if p.get("service") == service]
    cloned["findings"] = [f for f in cloned["findings"] if f.get("service") == service]
    status_counts: dict[str, int] = defaultdict(int)
    for op in cloned["operations"]:
        status_counts[op["authorization_status"]] += 1
    cloned["summary"] = {
        **cloned["summary"],
        "service_count": len(cloned["services"]),
        "operation_count": len(cloned["operations"]),
        "registered_operation_count": sum(1 for o in cloned["operations"] if o["registration_status"] == "EVIDENCE_FOUND"),
        "contract_only_operation_count": sum(1 for o in cloned["operations"] if o["registration_status"] == "CONTRACT_DECLARED_NOT_DISPATCHED"),
        "authorization_status_counts": dict(sorted(status_counts.items())),
        "manual_review_required_count": sum(1 for o in cloned["operations"] if o["manual_review_requirement"] == REVIEW_REQUIRED),
        "documented_public_operation_count": sum(1 for o in cloned["operations"] if o["documented_public_operation"]),
        "unresolved_opcode_count": sum(1 for o in cloned["operations"] if o["opcode"] is None),
        "missing_handler_count": sum(1 for o in cloned["operations"] if o["handler"] is None),
        "duplicate_opcode_count": len(cloned["duplicate_opcodes"]),
        "unresolved_dispatch_path_count": len(cloned["unresolved_dispatch_paths"]),
        "finding_count": len(cloned["findings"]),
    }
    return cloned


def compare_inventories(before: dict[str, Any], after: dict[str, Any]) -> dict[str, Any]:
    if not isinstance(before, dict) or not isinstance(after, dict):
        raise CoverageInputError("both inventory documents must be JSON objects")
    if "operations" not in before or "operations" not in after:
        raise CoverageInputError("inventory JSON is missing operations list")
    if not isinstance(before["operations"], list) or not isinstance(after["operations"], list):
        raise CoverageInputError("inventory operations must be a list")

    def key(op: dict[str, Any]) -> tuple[str, str, str]:
        return (op.get("service", ""), op.get("namespace", ""), op.get("operation_symbol", ""))

    before_map = {key(o): o for o in before["operations"]}
    after_map = {key(o): o for o in after["operations"]}
    added = [after_map[k] for k in sorted(set(after_map) - set(before_map))]
    removed = [before_map[k] for k in sorted(set(before_map) - set(after_map))]
    changed_opcodes = []
    changed_auth = []
    changed_public = []
    for k in sorted(set(before_map) & set(after_map)):
        old, new = before_map[k], after_map[k]
        if old.get("opcode") != new.get("opcode"):
            changed_opcodes.append({
                "service": k[0], "namespace": k[1], "operation_symbol": k[2],
                "before_opcode": old.get("opcode"), "after_opcode": new.get("opcode"),
                "before_status": old.get("opcode_resolution_status"),
                "after_status": new.get("opcode_resolution_status"),
                "requires_human_review": True,
            })
        old_calls = [(c.get("call"), c.get("file"), c.get("line"), c.get("scope")) for c in old.get("authorization_call_evidence", [])]
        new_calls = [(c.get("call"), c.get("file"), c.get("line"), c.get("scope")) for c in new.get("authorization_call_evidence", [])]
        if old_calls != new_calls or old.get("authorization_status") != new.get("authorization_status"):
            changed_auth.append({
                "service": k[0], "namespace": k[1], "operation_symbol": k[2],
                "before_status": old.get("authorization_status"),
                "after_status": new.get("authorization_status"),
                "before_calls": old_calls, "after_calls": new_calls,
                "requires_human_review": True,
            })
        if bool(old.get("documented_public_operation")) != bool(new.get("documented_public_operation")):
            changed_public.append({
                "service": k[0], "namespace": k[1], "operation_symbol": k[2],
                "before_public": bool(old.get("documented_public_operation")),
                "after_public": bool(new.get("documented_public_operation")),
                "requires_human_review": True,
            })

    def resolver_summary(doc: dict[str, Any]) -> dict[str, Any]:
        data = {}
        for svc in doc.get("services", []):
            resolver = svc.get("resolver_evidence", {})
            data[svc.get("service")] = {
                "status": resolver.get("status"),
                "production": [(p.get("resolver"), p.get("file"), p.get("line")) for p in resolver.get("production", [])],
                "canonical": (resolver.get("canonical") or {}).get("resolver"),
                "host_test": [(p.get("resolver"), p.get("file"), p.get("line")) for p in resolver.get("host_test_resolver", [])],
            }
        return data

    old_res = resolver_summary(before)
    new_res = resolver_summary(after)
    changed_resolvers = []
    for svc in sorted(set(old_res) | set(new_res)):
        if old_res.get(svc) != new_res.get(svc):
            changed_resolvers.append({
                "service": svc,
                "before": old_res.get(svc),
                "after": new_res.get(svc),
                "requires_human_review": True,
            })
    old_unresolved = {
        (p.get("service"), p.get("kind"), p.get("file"), p.get("line"), p.get("operation_symbol")): p
        for p in before.get("unresolved_dispatch_paths", [])
    }
    new_unresolved = {
        (p.get("service"), p.get("kind"), p.get("file"), p.get("line"), p.get("operation_symbol")): p
        for p in after.get("unresolved_dispatch_paths", [])
    }
    new_unresolved_paths = [new_unresolved[k] for k in sorted(set(new_unresolved) - set(old_unresolved))]
    identical = not (added or removed or changed_opcodes or changed_auth or changed_resolvers or new_unresolved_paths or changed_public)
    comparison = {
        "identical": identical,
        "added_operations": [{"service": o.get("service"), "namespace": o.get("namespace"), "operation_symbol": o.get("operation_symbol"), "opcode": o.get("opcode"), "status": REVIEW_REQUIRED} for o in added],
        "removed_operations": [{"service": o.get("service"), "namespace": o.get("namespace"), "operation_symbol": o.get("operation_symbol"), "opcode": o.get("opcode"), "status": REVIEW_REQUIRED} for o in removed],
        "changed_opcode_assignments": changed_opcodes,
        "changed_authorization_call_evidence": changed_auth,
        "changed_resolver_registration_evidence": changed_resolvers,
        "new_unresolved_dispatch_paths": new_unresolved_paths,
        "changed_public_operation_classification": changed_public,
    }
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_NAME,
        "before_source_revision": before.get("source_revision"),
        "after_source_revision": after.get("source_revision"),
        "classification": {
            "findings_require_human_review": True,
            "differences_are_not_automatically_confirmed_security_regressions": True,
            "note": "Static evidence comparison only. Review each difference against the source and contract.",
        },
        "comparison": comparison,
    }


def _render_markdown(report: dict[str, Any]) -> str:
    lines: list[str] = []
    lines.append("# IPC Authorization and Capability Evidence Report")
    lines.append("")
    lines.append(f"Tool: `{report['tool']}`")
    lines.append(f"Source revision: `{report['source_revision']}`")
    lines.append("")
    lines.append("This report is static evidence. It does not claim complete security verification. "
                 "No operation is marked verified secure. Manual review is required unless an accepted documented policy exemption is found.")
    lines.append("")
    lines.append("## Summary")
    lines.append("")
    s = report["summary"]
    lines.append("| Measure | Value |")
    lines.append("|---|---:|")
    for label, key in [
        ("Services", "service_count"),
        ("Operations", "operation_count"),
        ("Registered operations", "registered_operation_count"),
        ("Contract-only operations", "contract_only_operation_count"),
        ("Manual review required", "manual_review_required_count"),
        ("Documented public operations", "documented_public_operation_count"),
        ("Unresolved opcodes", "unresolved_opcode_count"),
        ("Missing handlers", "missing_handler_count"),
        ("Duplicate opcodes", "duplicate_opcode_count"),
        ("Unresolved dispatch paths", "unresolved_dispatch_path_count"),
        ("Findings", "finding_count"),
    ]:
        lines.append(f"| {label} | {s[key]} |")
    lines.append("")
    lines.append("Authorization status counts: " + ", ".join(
        f"`{k}`={v}" for k, v in sorted(s.get("authorization_status_counts", {}).items())
    ))
    lines.append("")
    lines.append("## Services")
    lines.append("")
    lines.append("| Service | Dispatchers | Operations | Contract status | Production resolver |")
    lines.append("|---|---|---:|---|---|")
    for svc in report["services"]:
        dispatchers = ", ".join(f"`{d['function']}`" for d in svc.get("dispatchers", [])) or "—"
        lines.append(
            f"| `{svc['service']}` | {dispatchers} | {svc.get('operation_count', 0)} | "
            f"`{svc.get('contract_status')}` | `{svc.get('resolver_evidence', {}).get('status')}` |"
        )
    lines.append("")
    lines.append("## Operations")
    lines.append("")
    lines.append("| Service | Namespace | Opcode | Operation | Handler | Registration | Authorization | Review | Source |")
    lines.append("|---|---|---:|---|---|---|---|---|---|")
    for op in report["operations"]:
        opcode = op["opcode"] if op["opcode"] is not None else "UNRESOLVED"
        handler = f"`{op['handler']}`" if op.get("handler") else "—"
        lines.append(
            f"| `{op['service']}` | `{op['namespace']}` | {opcode} | `{op['operation_symbol']}` | "
            f"{handler} | `{op['registration_status']}` | `{op['authorization_status']}` | "
            f"`{op['manual_review_requirement']}` | `{op['source_file']}:{op['source_line']}` |"
        )
    lines.append("")
    lines.append("## Unknown and Blocked Evidence")
    lines.append("")
    unknown_ops = [op for op in report["operations"]
                   if op["authorization_status"] in (UNKNOWN, BLOCKED, REVIEW_REQUIRED)
                   and not op.get("documented_public_operation")]
    if unknown_ops:
        lines.append("| Service | Operation | Opcode | Authorization | Contract | Ownership | Rights | Provenance |")
        lines.append("|---|---|---:|---|---|---|---|---|")
        for op in unknown_ops:
            ev = op["evidence"]
            lines.append(
                f"| `{op['service']}` | `{op['operation_symbol']}` | {op['opcode'] if op['opcode'] is not None else 'UNRESOLVED'} | "
                f"`{op['authorization_status']}` | `{op['authorization_contract_status']}` | "
                f"`{ev['resource_ownership']['status']}` | `{ev['required_rights']['status']}` | "
                f"`{ev['sender_identity_provenance']['status']}` |"
            )
    else:
        lines.append("None.")
    lines.append("")
    lines.append("## Findings")
    lines.append("")
    if report.get("findings"):
        lines.append("| Code | Service | Operation | Status | Location | Detail |")
        lines.append("|---|---|---|---|---|---|")
        for f in report["findings"]:
            loc = f"{f.get('file') or ''}:{f.get('line') or ''}" if f.get("file") else "—"
            lines.append(
                f"| `{f.get('code')}` | `{f.get('service') or ''}` | `{f.get('operation_symbol') or ''}` | "
                f"`{f.get('status')}` | `{loc}` | {f.get('detail', '')} |"
            )
    else:
        lines.append("None.")
    lines.append("")
    lines.append("## Duplicate Opcodes")
    lines.append("")
    if report.get("duplicate_opcodes"):
        for dup in report["duplicate_opcodes"]:
            lines.append(
                f"- `{dup['service']}` namespace `{dup['namespace']}` opcode `{dup['opcode']}`: "
                + ", ".join(f"`{x}`" for x in dup["operation_symbols"])
                + f" ({dup['status']})"
            )
    else:
        lines.append("None.")
    lines.append("")
    lines.append("## Unresolved Dispatch Patterns")
    lines.append("")
    if report.get("unresolved_dispatch_paths"):
        for path in report["unresolved_dispatch_paths"]:
            lines.append(
                f"- `{path.get('kind')}` `{path.get('service')}` "
                f"`{path.get('file')}:{path.get('line')}` ({path.get('status')}): {path.get('detail')}"
            )
    else:
        lines.append("None.")
    lines.append("")
    lines.append("## Upstream / External Evidence")
    lines.append("")
    lines.append("- Guest execution evidence: `NOT_RUN`")
    lines.append("- Hardware execution evidence: `NOT_RUN`")
    lines.append(f"- Services catalog: `{report.get('services_catalog', {}).get('status')}`")
    lines.append(f"- Policy exemptions configured: `{len(report.get('policy', {}).get('documented_public_operations', []))}`")
    lines.append("")
    lines.append("## Known Limitations")
    lines.append("")
    for lim in report.get("limitations", []):
        lines.append(f"- {lim}")
    lines.append("")
    return "\n".join(lines)


def _load_json(path: str) -> dict[str, Any]:
    p = Path(path)
    if not p.exists():
        raise CoverageInputError(f"input JSON file not found: {path}")
    try:
        data = json.loads(_read_text(p))
    except json.JSONDecodeError as exc:
        raise CoverageInputError(f"malformed JSON in {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise CoverageInputError(f"JSON input {path} must be an object")
    return data


def _write_output(text: str, output: str | None) -> None:
    if output:
        Path(output).write_text(text if text.endswith("\n") else text + "\n", encoding="utf-8")
    else:
        sys.stdout.write(text if text.endswith("\n") else text + "\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Static IPC authorization evidence coverage engine")
    parser.add_argument("--repo-root", default=str(Path(__file__).resolve().parents[2]))
    sub = parser.add_subparsers(dest="command", required=True)

    report_p = sub.add_parser("report", help="Generate an inventory report")
    report_p.add_argument("--format", choices=("json", "markdown"), default="json")
    report_p.add_argument("--service")
    report_p.add_argument("--output")

    compare_p = sub.add_parser("compare", help="Compare two inventory reports")
    compare_p.add_argument("--before", required=True)
    compare_p.add_argument("--after", required=True)
    compare_p.add_argument("--format", choices=("json", "markdown"), default="json")
    compare_p.add_argument("--output")

    args = parser.parse_args(argv)
    try:
        if args.command == "report":
            report = build_inventory(args.repo_root, service_filter=args.service)
            report = _filter_report(report, args.service)
            if args.format == "json":
                text = json.dumps(report, indent=2, sort_keys=True)
            else:
                text = _render_markdown(report)
            _write_output(text, args.output)
            return 0
        if args.command == "compare":
            before = _load_json(args.before)
            after = _load_json(args.after)
            result = compare_inventories(before, after)
            if args.format == "json":
                text = json.dumps(result, indent=2, sort_keys=True)
            else:
                text = _render_compare_markdown(result)
            _write_output(text, args.output)
            return 0 if result["comparison"]["identical"] else 1
    except CoverageInputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return exc.exit_code
    return 2


def _render_compare_markdown(result: dict[str, Any]) -> str:
    c = result["comparison"]
    lines = ["# IPC Authorization Evidence Comparison", ""]
    lines.append(f"Identical: `{c['identical']}`")
    lines.append("")
    lines.append("Differences require human review. They are not automatically confirmed security regressions.")
    lines.append("")
    sections = [
        ("Added operations", "added_operations"),
        ("Removed operations", "removed_operations"),
        ("Changed opcode assignments", "changed_opcode_assignments"),
        ("Changed authorization-call evidence", "changed_authorization_call_evidence"),
        ("Changed resolver registration evidence", "changed_resolver_registration_evidence"),
        ("New unresolved dispatch paths", "new_unresolved_dispatch_paths"),
        ("Changed public-operation classification", "changed_public_operation_classification"),
    ]
    for title, key in sections:
        lines.append(f"## {title}")
        lines.append("")
        items = c.get(key, [])
        if not items:
            lines.append("None.")
        else:
            for item in items:
                lines.append("- " + json.dumps(item, sort_keys=True))
        lines.append("")
    return "\n".join(lines)


if __name__ == "__main__":
    raise SystemExit(main())
