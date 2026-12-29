#!/usr/bin/env python3
"""Generate a bounded freestanding C signal catalogue from a DBC subset."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import tempfile
from dataclasses import dataclass, field
from decimal import Decimal, InvalidOperation
from fractions import Fraction
from pathlib import Path
from typing import Any


MAX_INPUT_BYTES = 1024 * 1024
MAX_MAPPING_BYTES = 64 * 1024
MAX_LINE_LENGTH = 4096
MAX_MESSAGES = 256
MAX_SIGNALS = 256
MAX_NAME_LENGTH = 128
MAX_NUMBER_LENGTH = 64
MAX_DECIMAL_EXPONENT = 18
DEFAULT_FRESHNESS_US = 50_000
INT32_MIN = -(1 << 31)
INT32_MAX = (1 << 31) - 1
INT64_MIN = -(1 << 63)
INT64_MAX = (1 << 63) - 1
UINT32_MAX = (1 << 32) - 1
UINT64_MAX = (1 << 64) - 1

MESSAGE_RE = re.compile(
    r"^BO_\s+(?P<raw_id>\d{1,10})\s+(?P<name>[^\s:]{1,128})\s*:\s*"
    r"(?P<length>\d{1,3})\s+(?P<transmitter>[^\s;]{1,128})\s*;?\s*$"
)
SIGNAL_RE = re.compile(
    r'^SG_\s+(?P<name>[^\s:]{1,128})(?:\s+(?P<mux>M|m\d+))?\s*:\s*'
    r'(?P<start>\d{1,3})\|(?P<length>\d{1,3})@(?P<endian>[01])'
    r'(?P<sign>[+-])\s*\((?P<factor>[^,()]{1,64}),'
    r'(?P<offset>[^,()]{1,64})\)\s*'
    r'\[(?P<minimum>[^\|\]]{1,64})\|(?P<maximum>[^\]]{1,64})\]\s*'
    r'"(?P<unit>(?:[^"\\]|\\.)*)"\s*(?P<receivers>[^;]*)\s*;?$'
)
IDENTIFIER_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
DECIMAL_RE = re.compile(
    r"^[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?$"
)
VFRAMEFORMAT_RE = re.compile(r'\bVFrameFormat\b')


class DBCError(Exception):
    """An invalid, unsupported, or unrepresentable DBC input."""

    def __init__(self, message: str, line: int | None = None):
        super().__init__(message)
        self.line = line


@dataclass
class Signal:
    name: str
    start_bit: int
    bit_length: int
    is_signed: bool
    byte_order: str
    factor_text: str
    factor: Fraction
    offset_text: str
    offset: int
    minimum_text: str
    maximum_text: str
    minimum: Fraction
    maximum: Fraction
    unit: str
    receivers: list[str]
    line: int
    qualified_name: str = ""
    signal_id: int = 0
    source_bus_id: int = 0
    unit_id: int = 0
    freshness_us: int = DEFAULT_FRESHNESS_US
    minimum_numerator: int = 0
    maximum_numerator: int = 0


@dataclass
class Message:
    raw_id: int
    can_id: int
    is_extended: bool
    name: str
    length: int
    transmitter: str
    line: int
    signals: list[Signal] = field(default_factory=list)


@dataclass
class MappingConfig:
    revision: str | None
    controllers: dict[str, int]
    signals: dict[str, dict[str, int]]
    unit_ids: dict[str, int]
    freshness_us: int | None
    canonical_json: str


def _parse_decimal(text: str, line: int, label: str) -> Fraction:
    token = text.strip()
    if len(token) == 0 or len(token) > MAX_NUMBER_LENGTH:
        raise DBCError(f"{label} numeric token length is invalid", line)
    if not DECIMAL_RE.fullmatch(token):
        raise DBCError(f"invalid {label} numeric token {token!r}", line)
    try:
        decimal_value = Decimal(token)
    except InvalidOperation as error:
        raise DBCError(f"invalid {label} value {token!r}", line) from error
    if not decimal_value.is_finite():
        raise DBCError(f"{label} must be finite", line)
    if abs(decimal_value.as_tuple().exponent) > MAX_DECIMAL_EXPONENT:
        raise DBCError(
            f"{label} exponent exceeds the supported +/-{MAX_DECIMAL_EXPONENT} bound",
            line,
        )
    return Fraction(decimal_value)


def _decode_dbc_string(value: str, line: int) -> str:
    output = bytearray()
    index = 0
    while index < len(value):
        char = value[index]
        if char != "\\":
            output.extend(char.encode("utf-8"))
            index += 1
            continue
        index += 1
        if index >= len(value):
            raise DBCError("unterminated escape in quoted DBC string", line)
        escaped = value[index]
        translations = {
            "n": "\n",
            "r": "\r",
            "t": "\t",
            '"': '"',
            "\\": "\\",
        }
        if escaped not in translations:
            raise DBCError(f"unsupported DBC string escape \\{escaped}", line)
        output.extend(translations[escaped].encode("utf-8"))
        index += 1
    try:
        return output.decode("utf-8")
    except UnicodeDecodeError as error:
        raise DBCError("quoted DBC string is not valid UTF-8", line) from error


def _json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def _reject_json_constant(value: str) -> None:
    raise ValueError(f"non-standard JSON number {value!r}")


def load_mapping(path: Path | None) -> MappingConfig:
    if path is None:
        raw: dict[str, Any] = {}
    else:
        try:
            data = path.read_bytes()
        except OSError as error:
            raise OSError(f"cannot read mapping file {path}: {error}") from error
        if len(data) > MAX_MAPPING_BYTES:
            raise DBCError(f"mapping file exceeds {MAX_MAPPING_BYTES} bytes")
        try:
            raw = json.loads(
                data.decode("utf-8"),
                object_pairs_hook=_json_object,
                parse_constant=_reject_json_constant,
            )
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError,
                RecursionError) as error:
            raise DBCError(f"invalid mapping JSON in {path}: {error}") from error
        if not isinstance(raw, dict):
            raise DBCError("mapping JSON top level must be an object")

    allowed = {"revision", "controllers", "signals", "unit_ids", "freshness_us"}
    unknown = set(raw) - allowed
    if unknown:
        raise DBCError(f"unknown mapping field(s): {', '.join(sorted(unknown))}")

    revision = raw.get("revision")
    if revision is not None and (
        not isinstance(revision, str) or len(revision) == 0 or len(revision) > 128
    ):
        raise DBCError("mapping revision must be a non-empty string of at most 128 characters")

    controllers_raw = raw.get("controllers", {})
    if not isinstance(controllers_raw, dict):
        raise DBCError("mapping field 'controllers' must be an object")
    controllers: dict[str, int] = {}
    for name, value in controllers_raw.items():
        if not isinstance(name, str) or not IDENTIFIER_RE.fullmatch(name):
            raise DBCError(f"invalid controller name in mapping: {name!r}")
        if type(value) is not int or not 0 <= value <= 255:
            raise DBCError(f"controller {name!r} ID must be in [0, 255]")
        controllers[name] = value

    signals_raw = raw.get("signals", {})
    if not isinstance(signals_raw, dict):
        raise DBCError("mapping field 'signals' must be an object")
    signals: dict[str, dict[str, int]] = {}
    for qualified_name, entry in signals_raw.items():
        if not isinstance(qualified_name, str) or not isinstance(entry, dict):
            raise DBCError("each signal mapping must be a qualified name and object")
        unknown_signal_keys = set(entry) - {"id", "unit_id", "freshness_us"}
        if unknown_signal_keys:
            raise DBCError(
                f"unknown mapping field(s) for {qualified_name}: "
                f"{', '.join(sorted(unknown_signal_keys))}"
            )
        values: dict[str, int] = {}
        if "id" in entry:
            value = entry["id"]
            if type(value) is not int or not 0 <= value <= 65535:
                raise DBCError(f"signal ID for {qualified_name!r} must be in [0, 65535]")
            values["id"] = value
        if "unit_id" in entry:
            value = entry["unit_id"]
            if type(value) is not int or not 0 <= value <= 65535:
                raise DBCError(f"unit ID for {qualified_name!r} must be in [0, 65535]")
            values["unit_id"] = value
        if "freshness_us" in entry:
            value = entry["freshness_us"]
            if type(value) is not int or not 0 <= value <= UINT64_MAX:
                raise DBCError(f"freshness for {qualified_name!r} is outside uint64")
            values["freshness_us"] = value
        signals[qualified_name] = values

    units_raw = raw.get("unit_ids", {})
    if not isinstance(units_raw, dict):
        raise DBCError("mapping field 'unit_ids' must be an object")
    unit_ids: dict[str, int] = {}
    for unit, value in units_raw.items():
        if not isinstance(unit, str):
            raise DBCError("unit_ids keys must be strings")
        if type(value) is not int or not 0 <= value <= 65535:
            raise DBCError(f"unit ID for {unit!r} must be in [0, 65535]")
        unit_ids[unit] = value

    freshness = raw.get("freshness_us")
    if freshness is not None and (
        type(freshness) is not int or not 0 <= freshness <= UINT64_MAX
    ):
        raise DBCError("mapping freshness_us must fit uint64")

    canonical = json.dumps(raw, sort_keys=True, separators=(",", ":"), ensure_ascii=True)
    return MappingConfig(
        revision=revision,
        controllers=controllers,
        signals=signals,
        unit_ids=unit_ids,
        freshness_us=freshness,
        canonical_json=canonical,
    )


def _validate_signal_layout(signal: Signal, payload_length: int) -> None:
    if signal.bit_length < 1 or signal.bit_length > 64:
        raise DBCError("signal bit length must be in [1, 64]", signal.line)
    if signal.start_bit < 0 or signal.start_bit >= payload_length * 8:
        raise DBCError("signal start bit is outside its message payload", signal.line)
    position = signal.start_bit
    for index in range(signal.bit_length):
        if position < 0 or position >= payload_length * 8:
            raise DBCError("signal bit range exceeds its message payload", signal.line)
        if index + 1 < signal.bit_length:
            if signal.byte_order == "little_endian":
                position += 1
            elif position % 8 == 0:
                position += 15
            else:
                position -= 1


def parse_dbc(path: Path, strict: bool = False) -> tuple[list[Message], list[str], bytes]:
    try:
        data = path.read_bytes()
    except OSError as error:
        raise OSError(f"cannot read DBC file {path}: {error}") from error
    if len(data) > MAX_INPUT_BYTES:
        raise DBCError(f"DBC input exceeds {MAX_INPUT_BYTES} bytes")
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as error:
        raise DBCError(f"DBC input is not valid UTF-8: {error}") from error

    messages: list[Message] = []
    diagnostics: list[str] = []
    declared_nodes: set[str] = set()
    message_names: set[str] = set()
    raw_ids: set[int] = set()
    total_signals = 0
    current: Message | None = None
    in_namespace = False

    def ignored_feature(line_number: int, feature: str) -> None:
        diagnostic = f"line {line_number}: ignored non-decoding {feature} metadata"
        if strict:
            raise DBCError(f"strict mode rejects {feature} metadata", line_number)
        diagnostics.append(diagnostic)

    for line_number, original_line in enumerate(text.splitlines(), 1):
        if len(original_line) > MAX_LINE_LENGTH:
            raise DBCError(f"line exceeds {MAX_LINE_LENGTH} characters", line_number)
        line = original_line.strip()
        if not line:
            continue
        if line.startswith("NS_") and re.match(r"^NS_\s*:", line):
            in_namespace = True
            continue
        if in_namespace and re.fullmatch(r"[A-Z][A-Z0-9_]*", line):
            continue
        in_namespace = False

        if line.startswith("VERSION"):
            if not re.fullmatch(r'VERSION\s+"(?:[^"\\]|\\.)*"', line):
                raise DBCError("malformed VERSION declaration", line_number)
            continue
        if line.startswith("BS_:"):
            continue
        if line.startswith("BU_:"):
            nodes = line[4:].strip().split()
            if len(nodes) > 256:
                raise DBCError("node count exceeds 256", line_number)
            for node in nodes:
                if len(node) > MAX_NAME_LENGTH or not IDENTIFIER_RE.fullmatch(node):
                    raise DBCError(f"invalid node name {node!r}", line_number)
                if node in declared_nodes:
                    raise DBCError(f"duplicate node name {node!r}", line_number)
                declared_nodes.add(node)
            continue
        if line.startswith(("SG_MUL_VAL_", "SIG_VALTYPE_", "BO_TX_BU_")):
            raise DBCError(
                f"unsupported DBC construct {line.split()[0]} affects signal interpretation",
                line_number,
            )
        if re.match(r"^BA_\s+", line) and VFRAMEFORMAT_RE.search(line):
            raise DBCError(
                "VFrameFormat attributes are unsupported; use the DBC extended-ID marker "
                "and Classical CAN lengths",
                line_number,
            )
        if line.startswith(("CM_", "VAL_", "BA_DEF_", "BA_DEF_DEF_", "BA_")):
            ignored_feature(line_number, line.split()[0])
            continue
        if line.startswith("BO_"):
            match = MESSAGE_RE.fullmatch(line)
            if match is None:
                raise DBCError("malformed message declaration", line_number)
            raw_id = int(match.group("raw_id"))
            name = match.group("name")
            length = int(match.group("length"))
            if raw_id > 0xFFFFFFFF:
                raise DBCError("DBC message ID exceeds the 32-bit DBC encoding", line_number)
            if raw_id in raw_ids:
                raise DBCError(f"duplicate DBC message ID {raw_id}", line_number)
            if name in message_names:
                raise DBCError(f"duplicate message name {name!r}", line_number)
            if len(name) > MAX_NAME_LENGTH:
                raise DBCError("message name exceeds the supported length", line_number)
            if length < 1 or length > 8:
                raise DBCError(
                    f"message length {length} is unsupported; Classical CAN length must be 1..8",
                    line_number,
                )
            extended = bool(raw_id & 0x80000000)
            can_id = raw_id & 0x7FFFFFFF if extended else raw_id
            if extended and can_id > 0x1FFFFFFF:
                raise DBCError("extended CAN identifier exceeds 29 bits", line_number)
            if not extended and can_id > 0x7FF:
                raise DBCError(
                    "standard CAN identifier exceeds 11 bits; extended DBC IDs require bit 31",
                    line_number,
                )
            transmitter = match.group("transmitter")
            if len(transmitter) > MAX_NAME_LENGTH:
                raise DBCError("transmitter name exceeds the supported length", line_number)
            if declared_nodes and transmitter not in declared_nodes:
                raise DBCError(
                    f"transmitter {transmitter!r} is not declared in BU_", line_number
                )
            if len(messages) >= MAX_MESSAGES:
                raise DBCError(f"message count exceeds {MAX_MESSAGES}", line_number)
            message = Message(
                raw_id=raw_id,
                can_id=can_id,
                is_extended=extended,
                name=name,
                length=length,
                transmitter=transmitter,
                line=line_number,
            )
            messages.append(message)
            message_names.add(name)
            raw_ids.add(raw_id)
            current = message
            continue
        if line.startswith("SG_"):
            if current is None:
                raise DBCError("signal declaration appears before a message", line_number)
            match = SIGNAL_RE.fullmatch(line)
            if match is None:
                raise DBCError("malformed signal declaration", line_number)
            if match.group("mux") is not None:
                raise DBCError(
                    "multiplexed signals are unsupported; no catalogue was generated",
                    line_number,
                )
            name = match.group("name")
            if any(signal.name == name for signal in current.signals):
                raise DBCError(
                    f"duplicate signal name {name!r} in message {current.name!r}",
                    line_number,
                )
            if total_signals >= MAX_SIGNALS:
                raise DBCError(f"signal count exceeds {MAX_SIGNALS}", line_number)

            factor_text = match.group("factor").strip()
            offset_text = match.group("offset").strip()
            minimum_text = match.group("minimum").strip()
            maximum_text = match.group("maximum").strip()
            factor = _parse_decimal(factor_text, line_number, "scale factor")
            offset_value = _parse_decimal(offset_text, line_number, "physical offset")
            minimum = _parse_decimal(minimum_text, line_number, "minimum")
            maximum = _parse_decimal(maximum_text, line_number, "maximum")
            if factor == 0:
                raise DBCError("scale factor must not be zero", line_number)
            if offset_value.denominator != 1:
                raise DBCError(
                    "fractional physical offset cannot be represented by the runtime ABI",
                    line_number,
                )
            offset = offset_value.numerator
            if offset < INT64_MIN or offset > INT64_MAX:
                raise DBCError("physical offset does not fit int64", line_number)
            if minimum > maximum:
                raise DBCError("minimum exceeds maximum", line_number)

            signal = Signal(
                name=name,
                start_bit=int(match.group("start")),
                bit_length=int(match.group("length")),
                is_signed=match.group("sign") == "-",
                byte_order=(
                    "little_endian" if match.group("endian") == "1"
                    else "motorola_msb_first"
                ),
                factor_text=factor_text,
                factor=factor,
                offset_text=offset_text,
                offset=offset,
                minimum_text=minimum_text,
                maximum_text=maximum_text,
                minimum=minimum,
                maximum=maximum,
                unit=_decode_dbc_string(match.group("unit"), line_number),
                receivers=[
                    receiver.strip()
                    for receiver in match.group("receivers").split(",")
                    if receiver.strip()
                ],
                line=line_number,
            )
            if any(
                len(receiver) > MAX_NAME_LENGTH
                or not IDENTIFIER_RE.fullmatch(receiver)
                for receiver in signal.receivers
            ):
                raise DBCError("invalid receiver node name", line_number)
            _validate_signal_layout(signal, current.length)
            current.signals.append(signal)
            total_signals += 1
            continue
        raise DBCError(
            f"unsupported or malformed DBC construct {line.split()[0]!r}",
            line_number,
        )

    if not messages or total_signals == 0:
        raise DBCError("DBC must contain at least one message and one signal")
    if declared_nodes:
        for message in messages:
            if message.transmitter not in declared_nodes:
                raise DBCError(
                    f"transmitter {message.transmitter!r} is not declared in BU_",
                    message.line,
                )
    return messages, diagnostics, data


def _stable_u16(value: str) -> int:
    return int.from_bytes(hashlib.sha256(value.encode("utf-8")).digest()[:4], "big") % 65535 + 1


def _check_i64(value: int, label: str, line: int) -> int:
    if value < INT64_MIN or value > INT64_MAX:
        raise DBCError(f"{label} does not fit int64", line)
    return value


def configure_catalogue(
    messages: list[Message],
    mapping: MappingConfig,
    controller_id: int | None,
    freshness_us: int | None,
) -> list[Signal]:
    if controller_id is not None and (
        type(controller_id) is not int or not 0 <= controller_id <= 255
    ):
        raise DBCError("fallback controller ID must be in [0, 255]")
    if freshness_us is not None and (
        type(freshness_us) is not int or not 0 <= freshness_us <= UINT64_MAX
    ):
        raise DBCError("fallback freshness must fit uint64")

    signals = [signal for message in messages for signal in message.signals]
    names = {f"{message.name}.{signal.name}" for message in messages for signal in message.signals}
    unknown_mappings = set(mapping.signals) - names
    if unknown_mappings:
        raise DBCError(
            f"mapping contains unknown signal(s): {', '.join(sorted(unknown_mappings))}"
        )
    nodes = {message.transmitter for message in messages}
    unknown_controllers = set(mapping.controllers) - nodes
    if unknown_controllers:
        raise DBCError(
            f"mapping contains unknown transmitter(s): {', '.join(sorted(unknown_controllers))}"
        )

    unit_names = {signal.unit for signal in signals}
    unknown_units = set(mapping.unit_ids) - unit_names
    if unknown_units:
        raise DBCError(f"mapping contains unknown unit(s): {', '.join(sorted(unknown_units))}")

    used_ids: dict[int, str] = {}
    used_units: dict[int, str] = {}
    unit_id_by_name: dict[str, int] = {}
    used_c_names: dict[str, str] = {}
    for message in messages:
        mapped_controller = mapping.controllers.get(message.transmitter, controller_id)
        if mapped_controller is None:
            raise DBCError(
                f"no controller mapping for transmitter {message.transmitter!r}",
                message.line,
            )
        for signal in message.signals:
            qualified_name = f"{message.name}.{signal.name}"
            signal.qualified_name = qualified_name
            overrides = mapping.signals.get(qualified_name, {})
            signal.signal_id = overrides.get("id", _stable_u16(qualified_name))
            if signal.signal_id in used_ids:
                raise DBCError(
                    f"signal ID collision between {used_ids[signal.signal_id]!r} "
                    f"and {qualified_name!r}; provide explicit IDs",
                    signal.line,
                )
            used_ids[signal.signal_id] = qualified_name

            c_name = re.sub(r"[^A-Za-z0-9_]", "_", qualified_name).upper()
            if c_name in used_c_names:
                raise DBCError(
                    f"C identifier collision after sanitization between "
                    f"{used_c_names[c_name]!r} and {qualified_name!r}",
                    signal.line,
                )
            used_c_names[c_name] = qualified_name

            signal.unit_id = (
                overrides["unit_id"]
                if "unit_id" in overrides
                else mapping.unit_ids[signal.unit]
                if signal.unit in mapping.unit_ids
                else 0
                if signal.unit == ""
                else _stable_u16(f"unit:{signal.unit}")
            )
            if (
                signal.unit in unit_id_by_name
                and unit_id_by_name[signal.unit] != signal.unit_id
            ):
                raise DBCError(
                    f"unit {signal.unit!r} has conflicting mapped unit IDs",
                    signal.line,
                )
            if signal.unit_id in used_units and used_units[signal.unit_id] != signal.unit:
                raise DBCError(
                    f"unit ID collision between {used_units[signal.unit_id]!r} "
                    f"and {signal.unit!r}; add explicit unit_ids",
                    signal.line,
                )
            used_units[signal.unit_id] = signal.unit
            unit_id_by_name[signal.unit] = signal.unit_id

            signal.source_bus_id = mapped_controller
            signal.freshness_us = overrides.get(
                "freshness_us",
                freshness_us
                if freshness_us is not None
                else mapping.freshness_us
                if mapping.freshness_us is not None
                else DEFAULT_FRESHNESS_US,
            )
            if signal.factor.numerator < INT32_MIN or signal.factor.numerator > INT32_MAX:
                raise DBCError("scale numerator does not fit int32", signal.line)
            if signal.factor.denominator < 1 or signal.factor.denominator > UINT32_MAX:
                raise DBCError("scale denominator does not fit uint32", signal.line)
            if signal.freshness_us < 0 or signal.freshness_us > UINT64_MAX:
                raise DBCError("freshness limit does not fit uint64", signal.line)

            minimum_numerator = signal.minimum * signal.factor.denominator
            maximum_numerator = signal.maximum * signal.factor.denominator
            if (
                minimum_numerator.denominator != 1
                or maximum_numerator.denominator != 1
            ):
                raise DBCError(
                    "minimum or maximum is not exactly representable in runtime numerator units",
                    signal.line,
                )
            signal.minimum_numerator = _check_i64(
                minimum_numerator.numerator,
                "minimum in runtime numerator units",
                signal.line,
            )
            signal.maximum_numerator = _check_i64(
                maximum_numerator.numerator,
                "maximum in runtime numerator units",
                signal.line,
            )
            if signal.minimum_numerator > signal.maximum_numerator:
                raise DBCError(
                    "minimum exceeds maximum after exact runtime conversion", signal.line
                )

            offset_term = _check_i64(
                signal.offset * signal.factor.denominator,
                "scaled physical offset",
                signal.line,
            )
            raw_minimum = (
                -(1 << (signal.bit_length - 1))
                if signal.is_signed
                else 0
            )
            raw_maximum = (
                (1 << (signal.bit_length - 1)) - 1
                if signal.is_signed
                else (1 << signal.bit_length) - 1
            )
            if not signal.is_signed and signal.bit_length == 64:
                raise DBCError(
                    "64-bit unsigned domain exceeds the runtime's signed numerator range",
                    signal.line,
                )
            _check_i64(raw_minimum * signal.factor.numerator, "scaled raw minimum", signal.line)
            _check_i64(raw_maximum * signal.factor.numerator, "scaled raw maximum", signal.line)
            _check_i64(
                raw_minimum * signal.factor.numerator + offset_term,
                "minimum decoded value numerator",
                signal.line,
            )
            _check_i64(
                raw_maximum * signal.factor.numerator + offset_term,
                "maximum decoded value numerator",
                signal.line,
            )
    return signals


def _c_integer(
    value: int,
    macro: str,
    minimum_value: int | None = None,
    minimum_macro: str | None = None,
    maximum_value: int | None = None,
    maximum_macro: str | None = None,
) -> str:
    if minimum_macro is not None and value == minimum_value:
        return minimum_macro
    if maximum_macro is not None and value == maximum_value:
        return maximum_macro
    if value < 0:
        return f"-{macro}({abs(value)})"
    return f"{macro}({value})"


def _c_string(value: str) -> str:
    encoded = value.encode("utf-8")
    pieces: list[str] = ['"']
    for byte in encoded:
        if byte == 0x22:
            pieces.append(r"\"")
        elif byte == 0x5C:
            pieces.append(r"\\")
        elif byte == 0x0A:
            pieces.append(r"\n")
        elif byte == 0x0D:
            pieces.append(r"\r")
        elif byte == 0x09:
            pieces.append(r"\t")
        elif 0x20 <= byte <= 0x7E:
            pieces.append(chr(byte))
        else:
            pieces.append(f"\\{byte:03o}")
    pieces.append('"')
    return "".join(pieces)


def _c_name(signal: Signal) -> str:
    name = re.sub(r"[^A-Za-z0-9_]", "_", signal.qualified_name).upper()
    return f"BH_VEHICLE_SIGNAL_ID_{name}"


def render_header(
    signals: list[Signal],
    input_sha256: str,
    revision: str,
    configuration_sha256: str,
) -> str:
    lines = [
        "#ifndef BH_VEHICLE_GENERATED_SIGNAL_CATALOGUE_H",
        "#define BH_VEHICLE_GENERATED_SIGNAL_CATALOGUE_H",
        "",
        "#include <stdint.h>",
        "#include <bharat/vehicle/bh_vehicle_signals.h>",
        "",
        f"#define BH_VEHICLE_GENERATED_SIGNAL_COUNT {len(signals)}U",
        f'#define BH_VEHICLE_GENERATED_INPUT_SHA256 "{input_sha256}"',
        f'#define BH_VEHICLE_GENERATED_CONFIGURATION_SHA256 "{configuration_sha256}"',
        f"#define BH_VEHICLE_GENERATED_REVISION {_c_string(revision)}",
        "",
        "enum {",
    ]
    for index, signal in enumerate(signals):
        suffix = "," if index + 1 < len(signals) else ""
        lines.append(f"    {_c_name(signal)} = {signal.signal_id}{suffix}")
    lines.extend([
        "};",
        "",
        "extern const bh_vehicle_signal_definition_t",
        "    bh_vehicle_signal_generated_definitions[BH_VEHICLE_GENERATED_SIGNAL_COUNT];",
        "extern const uint16_t bh_vehicle_signal_generated_definition_count;",
        "",
        "#endif",
        "",
    ])
    return "\n".join(lines)


def render_source(messages: list[Message], signals: list[Signal]) -> str:
    message_by_signal = {
        signal.qualified_name: message
        for message in messages
        for signal in message.signals
    }
    lines = [
        '#include "vehicle_signal_catalogue.h"',
        "",
        "const bh_vehicle_signal_definition_t",
        "bh_vehicle_signal_generated_definitions[BH_VEHICLE_GENERATED_SIGNAL_COUNT] = {",
    ]
    for signal in signals:
        message = message_by_signal[signal.qualified_name]
        lines.extend([
            "    {",
            f"        .signal_id = {_c_integer(signal.signal_id, 'UINT16_C')},",
            f"        .source_bus_id = {_c_integer(signal.source_bus_id, 'UINT8_C')},",
            f"        .can_id = {_c_integer(message.can_id, 'UINT32_C')},",
            f"        .can_id_extended = {'true' if message.is_extended else 'false'},",
            f"        .start_bit = {_c_integer(signal.start_bit, 'UINT8_C')},",
            f"        .bit_length = {_c_integer(signal.bit_length, 'UINT8_C')},",
            f"        .is_signed = {'true' if signal.is_signed else 'false'},",
            "        .byte_order = "
            + (
                "BH_VEHICLE_SIGNAL_LITTLE_ENDIAN,"
                if signal.byte_order == "little_endian"
                else "BH_VEHICLE_SIGNAL_MOTOROLA_MSB_FIRST,"
            ),
            f"        .scale_numerator = {_c_integer(signal.factor.numerator, 'INT32_C', INT32_MIN, 'INT32_MIN', INT32_MAX, 'INT32_MAX')},",
            f"        .scale_denominator = {_c_integer(signal.factor.denominator, 'UINT32_C')},",
            f"        .physical_offset = {_c_integer(signal.offset, 'INT64_C', INT64_MIN, 'INT64_MIN', INT64_MAX, 'INT64_MAX')},",
            f"        .minimum_value_numerator = {_c_integer(signal.minimum_numerator, 'INT64_C', INT64_MIN, 'INT64_MIN', INT64_MAX, 'INT64_MAX')},",
            f"        .maximum_value_numerator = {_c_integer(signal.maximum_numerator, 'INT64_C', INT64_MIN, 'INT64_MIN', INT64_MAX, 'INT64_MAX')},",
            f"        .unit_id = {_c_integer(signal.unit_id, 'UINT16_C')},",
            f"        .max_sample_age_us = {_c_integer(signal.freshness_us, 'UINT64_C')},",
            "    },",
        ])
    lines.extend([
        "};",
        "",
        "const uint16_t bh_vehicle_signal_generated_definition_count =",
        "    BH_VEHICLE_GENERATED_SIGNAL_COUNT;",
        "",
    ])
    return "\n".join(lines)


def build_metadata(
    messages: list[Message],
    signals: list[Signal],
    diagnostics: list[str],
    input_sha256: str,
    revision: str,
    configuration_sha256: str,
) -> dict[str, Any]:
    message_by_signal = {
        signal.qualified_name: message
        for message in messages
        for signal in message.signals
    }
    return {
        "schema_version": 1,
        "subset": "Classical CAN, normal addressing, no multiplexing or floating-point signals",
        "input_sha256": input_sha256,
        "configuration_sha256": configuration_sha256,
        "configuration_revision": revision,
        "messages": [
            {
                "name": message.name,
                "dbc_raw_id": message.raw_id,
                "can_id": message.can_id,
                "is_extended": message.is_extended,
                "payload_length": message.length,
                "transmitter": message.transmitter,
                "receivers": sorted({
                    receiver
                    for signal in message.signals
                    for receiver in signal.receivers
                }),
                "signal_names": [signal.name for signal in message.signals],
            }
            for message in messages
        ],
        "signals": [
            {
                "name": signal.name,
                "message": message_by_signal[signal.qualified_name].name,
                "qualified_name": signal.qualified_name,
                "generated_signal_id": signal.signal_id,
                "source_bus_id": signal.source_bus_id,
                "can_id": message_by_signal[signal.qualified_name].can_id,
                "is_extended": message_by_signal[signal.qualified_name].is_extended,
                "start_bit": signal.start_bit,
                "bit_length": signal.bit_length,
                "is_signed": signal.is_signed,
                "byte_order": signal.byte_order,
                "scale_factor": {
                    "dbc_decimal": signal.factor_text,
                    "numerator": signal.factor.numerator,
                    "denominator": signal.factor.denominator,
                },
                "physical_offset": {
                    "dbc_decimal": signal.offset_text,
                    "integer": signal.offset,
                },
                "valid_range": {
                    "dbc_minimum": signal.minimum_text,
                    "dbc_maximum": signal.maximum_text,
                    "minimum_numerator": signal.minimum_numerator,
                    "maximum_numerator": signal.maximum_numerator,
                    "denominator": signal.factor.denominator,
                },
                "unit": signal.unit,
                "unit_id": signal.unit_id,
                "freshness_us": signal.freshness_us,
                "transmitter": message_by_signal[signal.qualified_name].transmitter,
                "receivers": signal.receivers,
                "dbc_line": signal.line,
            }
            for signal in signals
        ],
        "diagnostics": diagnostics,
        "unsupported_features": diagnostics,
    }


def generate(
    input_path: Path,
    output_dir: Path,
    mapping_path: Path | None = None,
    controller_id: int | None = None,
    freshness_us: int | None = None,
    strict: bool = False,
    metadata: bool = False,
) -> list[Path]:
    messages, diagnostics, input_bytes = parse_dbc(input_path, strict)
    mapping = load_mapping(mapping_path)
    signals = configure_catalogue(messages, mapping, controller_id, freshness_us)
    input_sha256 = hashlib.sha256(input_bytes).hexdigest()
    configuration_identity = json.dumps(
        {
            "input_sha256": input_sha256,
            "mapping": json.loads(mapping.canonical_json),
            "fallback_controller_id": controller_id,
            "fallback_freshness_us": (
                freshness_us
                if freshness_us is not None
                else mapping.freshness_us
                if mapping.freshness_us is not None
                else DEFAULT_FRESHNESS_US
            ),
        },
        sort_keys=True,
        separators=(",", ":"),
        ensure_ascii=True,
    )
    configuration_sha256 = hashlib.sha256(
        configuration_identity.encode("ascii")
    ).hexdigest()
    revision = mapping.revision or configuration_sha256

    outputs = {
        "vehicle_signal_catalogue.h": render_header(
            signals, input_sha256, revision, configuration_sha256
        ),
        "vehicle_signal_catalogue.c": render_source(messages, signals),
    }
    if metadata:
        outputs["vehicle_signal_catalogue.json"] = json.dumps(
            build_metadata(
                messages,
                signals,
                diagnostics,
                input_sha256,
                revision,
                configuration_sha256,
            ),
            sort_keys=True,
            indent=2,
            ensure_ascii=True,
        ) + "\n"

    protected_paths = {input_path.resolve()}
    if mapping_path is not None:
        protected_paths.add(mapping_path.resolve())
    for filename in outputs:
        destination = (output_dir / filename).resolve()
        if destination in protected_paths:
            raise DBCError(f"generated output would overwrite input file {destination}")

    try:
        output_dir.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise OSError(f"cannot create output directory {output_dir}: {error}") from error

    written: list[Path] = []
    for filename, content in outputs.items():
        destination = output_dir / filename
        temporary_name: str | None = None
        try:
            with tempfile.NamedTemporaryFile(
                mode="w",
                encoding="utf-8",
                newline="\n",
                dir=output_dir,
                prefix=f".{filename}.",
                delete=False,
            ) as temporary:
                temporary_name = temporary.name
                temporary.write(content)
            Path(temporary_name).replace(destination)
            written.append(destination)
        except OSError as error:
            if temporary_name is not None:
                Path(temporary_name).unlink(missing_ok=True)
            raise OSError(f"cannot write generated file {destination}: {error}") from error
    return written


def _argument_integer(value: str) -> int:
    try:
        return int(value, 0)
    except ValueError as error:
        raise argparse.ArgumentTypeError(f"invalid integer {value!r}") from error


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Generate a static C signal catalogue from a bounded Classical CAN DBC subset."
    )
    parser.add_argument("--input", required=True, type=Path, help="input DBC file")
    parser.add_argument("--output-dir", required=True, type=Path, help="generated output directory")
    parser.add_argument("--mapping", type=Path, help="optional JSON ID/controller/unit mapping")
    parser.add_argument(
        "--controller-id",
        type=_argument_integer,
        help="fallback controller/bus ID for unmapped DBC transmitters (0..255)",
    )
    parser.add_argument(
        "--freshness-us",
        type=_argument_integer,
        help="default maximum sample age in microseconds",
    )
    parser.add_argument("--metadata", action="store_true", help="also emit JSON metadata")
    parser.add_argument("--strict", action="store_true", help="reject ignored non-decoding metadata")
    args = parser.parse_args(argv)

    if args.controller_id is not None and not 0 <= args.controller_id <= 255:
        parser.error("--controller-id must be in [0, 255]")
    if args.freshness_us is not None and not 0 <= args.freshness_us <= UINT64_MAX:
        parser.error("--freshness-us must fit uint64")

    try:
        outputs = generate(
            input_path=args.input,
            output_dir=args.output_dir,
            mapping_path=args.mapping,
            controller_id=args.controller_id,
            freshness_us=args.freshness_us,
            strict=args.strict,
            metadata=args.metadata,
        )
    except DBCError as error:
        location = f"{args.input}:{error.line}" if error.line is not None else str(args.input)
        print(f"{location}: {error}", file=sys.stderr)
        return 2
    except OSError as error:
        print(error, file=sys.stderr)
        return 3

    print(f"Generated {len(outputs)} file(s) for {args.input}:")
    for output in outputs:
        print(f"  {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
