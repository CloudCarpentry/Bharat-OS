"""Reads what the build made: the kernel file, its map and the boot module file.

Every length and position in these files is checked before it is used. A file that is cut off
or damaged is an ImageProblem, never a smaller image.
"""

import re
import struct
from dataclasses import dataclass, field

MODULE_MAGIC = 0xB4A2D1A5
MODULE_VERSION = 0x0100
MODULE_HEADER = struct.Struct("<IIIIIIIIIII32s32s20s")

ALLOCATED = 0x2
NO_BITS = 8
LOADED = 1  # the kind of a program header that the loader copies to memory
EXTENDED_NUMBERS = 0xFF00


class ImageProblem(ValueError):
    """The image is not what the pack says, or cannot be read."""


def _read(layout: struct.Struct, data: bytes, offset: int, what: str) -> tuple:
    if offset < 0 or offset + layout.size > len(data):
        raise ImageProblem(f"{what} is cut off")
    return layout.unpack_from(data, offset)


@dataclass
class Module:
    name: str
    payload: bytes


def read_modules(bundle: bytes) -> list:
    """The programs in the boot module file."""
    modules, offset = [], 0
    while offset < len(bundle):
        header = _read(MODULE_HEADER, bundle, offset, "the boot module file")
        magic, version, header_size, _, payload_offset, payload_size = header[:6]
        name_length, name_bytes = header[9], header[12]
        if magic != MODULE_MAGIC or version != MODULE_VERSION or header_size != MODULE_HEADER.size:
            raise ImageProblem(f"the boot module file is damaged at byte {offset}")
        name = name_bytes.rstrip(b"\0")
        if not name or name_length != len(name) or not re.fullmatch(rb"[a-z0-9_-]+/[a-z0-9_-]+", name):
            raise ImageProblem(f"the boot module at byte {offset} has a damaged name")
        name = name.decode("ascii")
        if payload_offset < header_size or payload_size == 0:
            raise ImageProblem(f"the boot module {name} has no program")
        start = offset + payload_offset
        end = start + payload_size
        if end > len(bundle):
            raise ImageProblem(f"the boot module {name} is cut off")
        if any(module.name == name for module in modules):
            raise ImageProblem(f"the boot module {name} is there twice")
        modules.append(Module(name, bundle[start:end]))
        offset = end
    if not modules:
        raise ImageProblem("the boot module file is empty")
    return modules


@dataclass
class Elf:
    sections: dict = field(default_factory=dict)  # of the ones in memory: name -> (bytes, cleared)
    file_bytes: int = 0
    ram_bytes: int = 0


# (header, its field positions, section header, positions, program header, positions)
_ELF_LAYOUTS = {
    1: (struct.Struct("<16sHHIIIIIHHHHHH"), struct.Struct("<IIIIIIIIII"), struct.Struct("<IIIIIIII"),
        {"kind": 0, "offset": 1, "file": 4, "memory": 5}),
    2: (struct.Struct("<16sHHIQQQIHHHHHH"), struct.Struct("<IIQQQQIIQQ"), struct.Struct("<IIQQQQQQ"),
        {"kind": 0, "offset": 2, "file": 5, "memory": 6}),
}


def _table(layout: struct.Struct, data: bytes, offset: int, entry_size: int, count: int, what: str) -> list:
    if count == 0:
        return []
    if entry_size < layout.size or count >= EXTENDED_NUMBERS:
        raise ImageProblem(f"{what} is damaged")
    return [_read(layout, data, offset + index * entry_size, what) for index in range(count)]


def read_elf(data: bytes, what: str) -> Elf:
    """The sizes that an ELF file declares: in the file, and in memory with cleared memory."""
    if data[:4] != b"\x7fELF" or len(data) < 16 or data[4] not in _ELF_LAYOUTS or data[5] != 1:
        raise ImageProblem(f"{what} is not a little-endian ELF file")
    head, section_layout, program_layout, positions = _ELF_LAYOUTS[data[4]]
    values = _read(head, data, 0, what)
    program_offset, section_offset = values[5], values[6]
    program_size, program_count, section_size, section_count, names_index = values[9:14]
    elf = Elf()

    for program in _table(program_layout, data, program_offset, program_size, program_count,
                          f"the program table of {what}"):
        if program[positions["kind"]] != LOADED:
            continue
        in_file, in_memory = program[positions["file"]], program[positions["memory"]]
        if program[positions["offset"]] + in_file > len(data) or in_file > in_memory:
            raise ImageProblem(f"{what} is cut off or damaged: a segment is not in the file")
        elf.file_bytes += in_file
        elf.ram_bytes += in_memory

    sections = _table(section_layout, data, section_offset, section_size, section_count,
                      f"the section table of {what}")
    if not sections:
        return elf
    if names_index >= len(sections):
        raise ImageProblem(f"{what} has no section names")

    def body(section: tuple) -> bytes:
        start, size = section[4], section[5]
        if start + size > len(data):
            raise ImageProblem(f"{what} is cut off: a section is not in the file")
        return data[start:start + size]

    names = body(sections[names_index])
    for section in sections:
        name_at, kind, flags, size = section[0], section[1], section[2], section[5]
        if not flags & ALLOCATED:
            continue
        end = names.find(b"\0", name_at)
        if name_at >= len(names) or end < 0:
            raise ImageProblem(f"{what} has a damaged section name")
        name = names[name_at:end].decode("ascii", errors="replace")
        if kind != NO_BITS:
            body(section)
        before, _ = elf.sections.get(name, (0, False))
        elf.sections[name] = (before + size, kind == NO_BITS)
    return elf


def kernel_sizes(elf: Elf) -> dict:
    """What the kernel needs, in bytes. Its sections count, not the padding between them."""
    if not elf.sections:
        raise ImageProblem("the kernel file has no sections")
    stored = sum(size for size, cleared in elf.sections.values() if not cleared)
    cleared_bytes = sum(size for size, cleared in elf.sections.values() if cleared)
    return {"kernel_file_bytes": stored, "kernel_ram_bytes": stored + cleared_bytes}


_MAP_LINE = re.compile(r"^ *[0-9a-f]+ +[0-9a-f]+ +([0-9a-f]+) +\d+ (?P<rest>.*)$")
_MAP_OBJECT = re.compile(r"^ {8}(\S.*?):\((\S+)\)$")
_MAP_SYMBOL = re.compile(r"^ {16}(\S+)$")


def read_map_sizes(map_text: str, sections: dict) -> tuple:
    """({object as named in the map: [bytes in the file, bytes in RAM]}, {symbol: bytes})

    For the map of LLD, which links every kernel here. sections: of the kernel's Elf.
    """
    objects, symbols, cleared = {}, {}, None
    for line in map_text.splitlines():
        found = _MAP_LINE.match(line)
        if not found:
            continue
        size, rest = int(found.group(1), 16), found.group("rest")
        if not rest.startswith(" "):
            section = sections.get(rest)
            cleared = section[1] if section else None  # None: not in memory
            continue
        if cleared is None:
            continue
        in_object, symbol = _MAP_OBJECT.match(rest), _MAP_SYMBOL.match(rest)
        if in_object:
            sizes = objects.setdefault(in_object.group(1), [0, 0])
            sizes[0] += 0 if cleared else size
            sizes[1] += size
        elif symbol:
            symbols[symbol.group(1)] = symbols.get(symbol.group(1), 0) + size
    if not objects:
        raise ImageProblem("the kernel map has no sizes; it must be a map of LLD")
    return objects, symbols
