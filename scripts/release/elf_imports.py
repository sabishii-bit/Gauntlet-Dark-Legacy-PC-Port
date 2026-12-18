from __future__ import annotations

import os
from pathlib import Path
import re
import struct
from typing import BinaryIO, Dict, FrozenSet, Iterable, List, NamedTuple, Optional, Tuple

ELF_MAGIC = b"\x7fELF"
ELF_CLASS_64 = 2
ELF_LITTLE_ENDIAN = 1
ELF_MACHINE_X86_64 = 62
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
SECTION_HEADER = struct.Struct("<IIQQQQIIQQ")
DYNAMIC_ENTRY = struct.Struct("<qQ")
VERSION_NEED = struct.Struct("<HHIII")
VERSION_NEED_AUX = struct.Struct("<IHHII")
SHT_DYNAMIC = 6
SHT_GNU_VERNEED = 0x6FFFFFFE
DT_NULL = 0
DT_NEEDED = 1
DT_RPATH = 15
DT_RUNPATH = 29
DYNAMIC_STRINGS = (DT_NEEDED, DT_RPATH, DT_RUNPATH)
MAX_TABLE = 16 << 20
GLIBC_VERSION = re.compile(r"GLIBC_([0-9]+(?:\.[0-9]+)+)")
VERSION_FAMILIES = ("GLIBC", "GLIBCXX", "CXXABI", "GCC")
FAMILY_VERSION = re.compile(r"(GLIBC|GLIBCXX|CXXABI|GCC)_([0-9]+(?:\.[0-9]+)+)")
GLIBC_CEILING = (2, 39)
ENTRY_NEEDED = frozenset({"libgcc_s.so.1", "libc.so.6", "ld-linux-x86-64.so.2"})
WINDOW_NEEDED = frozenset({
    "libgdk-3.so.0", "libgdk_pixbuf-2.0.so.0", "libcairo.so.2", "libgobject-2.0.so.0",
    "libglib-2.0.so.0", "libdbus-1.so.3", "libwebkit2gtk-4.1.so.0", "libgtk-3.so.0",
    "libsoup-3.0.so.0", "libgio-2.0.so.0", "libjavascriptcoregtk-4.1.so.0", "libgcc_s.so.1",
    "libm.so.6", "libc.so.6", "ld-linux-x86-64.so.2"})


class ImportsError(ValueError):
    pass


class ElfImports(NamedTuple):
    needed: Tuple[str, ...]
    glibc: Tuple[int, ...]


class ElfDynamic(NamedTuple):
    needed: Tuple[str, ...]
    runpath: Optional[str]
    rpath: Optional[str]
    versions: Dict[str, Tuple[int, ...]]


class Section(NamedTuple):
    kind: int
    offset: int
    size: int
    link: int
    info: int


def dotted(version: Tuple[int, ...]) -> str:
    return ".".join(str(part) for part in version)


def table_bytes(stream: BinaryIO, length: int, path: Path, at: int, size: int) -> bytes:
    if size > MAX_TABLE or at > length or size > length - at:
        raise ImportsError(f"{path} has an ELF table that runs past its end")
    stream.seek(at)
    data = stream.read(size)
    if len(data) != size:
        raise ImportsError(f"{path} has an ELF table that runs past its end")
    return data


def string_at(table: bytes, at: int, path: Path) -> str:
    end = table.find(b"\0", at)
    if at >= len(table) or end < 0:
        raise ImportsError(f"{path} names a string outside its string table")
    return table[at:end].decode("ascii")


def section_headers(stream: BinaryIO, length: int, path: Path) -> List[Section]:
    header = stream.read(ELF_HEADER.size)
    if len(header) != ELF_HEADER.size:
        raise ImportsError(f"{path} is not an x86-64 ELF64 program")
    (ident, _, machine, _, _, _, at, _, _, _, _, entry_size, count,
     _) = ELF_HEADER.unpack(header)
    if (ident[:len(ELF_MAGIC)] != ELF_MAGIC or ident[4] != ELF_CLASS_64
            or ident[5] != ELF_LITTLE_ENDIAN or machine != ELF_MACHINE_X86_64):
        raise ImportsError(f"{path} is not an x86-64 ELF64 program")
    if count == 0 or entry_size != SECTION_HEADER.size:
        raise ImportsError(f"{path} carries no ELF64 section headers to read its imports from")
    table = table_bytes(stream, length, path, at, count * SECTION_HEADER.size)
    sections = []
    for start in range(0, len(table), SECTION_HEADER.size):
        _, kind, _, _, offset, size, link, info, _, _ = SECTION_HEADER.unpack_from(table, start)
        sections.append(Section(kind, offset, size, link, info))
    return sections


def linked_strings(stream: BinaryIO, length: int, path: Path, sections: List[Section],
                   section: Section, read: Dict[int, bytes]) -> bytes:
    if section.link >= len(sections):
        raise ImportsError(f"{path} links a table to a section it does not have")
    if section.link not in read:
        strings = sections[section.link]
        read[section.link] = table_bytes(stream, length, path, strings.offset, strings.size)
    return read[section.link]


def dynamic_strings(data: bytes, strings: bytes, path: Path) -> List[Tuple[int, str]]:
    found = []
    for start in range(0, len(data) - DYNAMIC_ENTRY.size + 1, DYNAMIC_ENTRY.size):
        tag, value = DYNAMIC_ENTRY.unpack_from(data, start)
        if tag == DT_NULL:
            break
        if tag in DYNAMIC_STRINGS:
            found.append((tag, string_at(strings, value, path)))
    return found


def needed_names(data: bytes, strings: bytes, path: Path) -> List[str]:
    return [name for tag, name in dynamic_strings(data, strings, path) if tag == DT_NEEDED]


def needed_versions(data: bytes, count: int, strings: bytes, path: Path) -> List[str]:
    names = []
    at = 0
    for _ in range(count):
        _, auxiliaries, _, first, following = VERSION_NEED.unpack_from(data, at)
        point = at + first
        for _ in range(auxiliaries):
            _, _, _, name, step = VERSION_NEED_AUX.unpack_from(data, point)
            names.append(string_at(strings, name, path))
            if step == 0:
                break
            point += step
        if following == 0:
            break
        at += following
    return names


def highest_glibc(names: Iterable[str]) -> Tuple[int, ...]:
    found = [tuple(int(part) for part in match.group(1).split("."))
             for match in map(GLIBC_VERSION.fullmatch, names) if match]
    return max(found, default=())


def highest_versions(names: Iterable[str]) -> Dict[str, Tuple[int, ...]]:
    highest: Dict[str, Tuple[int, ...]] = {}
    for match in map(FAMILY_VERSION.fullmatch, names):
        if match:
            version = tuple(int(part) for part in match.group(2).split("."))
            highest[match.group(1)] = max(highest.get(match.group(1), ()), version)
    return highest


def read_dynamic(path: Path) -> ElfDynamic:
    with open(path, "rb") as stream:
        length = os.fstat(stream.fileno()).st_size
        try:
            sections = section_headers(stream, length, path)
            read: Dict[int, bytes] = {}
            entries: List[Tuple[int, str]] = []
            versions: List[str] = []
            for section in sections:
                if section.kind not in (SHT_DYNAMIC, SHT_GNU_VERNEED):
                    continue
                strings = linked_strings(stream, length, path, sections, section, read)
                data = table_bytes(stream, length, path, section.offset, section.size)
                if section.kind == SHT_DYNAMIC:
                    entries += dynamic_strings(data, strings, path)
                else:
                    versions += needed_versions(data, section.info, strings, path)
        except (struct.error, UnicodeDecodeError) as error:
            raise ImportsError(f"{path} has unreadable ELF import tables: {error}") from None
    first = {tag: next((name for kind, name in entries if kind == tag), None)
             for tag in (DT_RPATH, DT_RUNPATH)}
    return ElfDynamic(tuple(name for tag, name in entries if tag == DT_NEEDED),
                      first[DT_RUNPATH], first[DT_RPATH], highest_versions(versions))


def read_imports(path: Path) -> ElfImports:
    found = read_dynamic(path)
    return ElfImports(found.needed, found.versions.get("GLIBC", ()))


def refusals(path: Path, found: ElfImports, allowed: Optional[FrozenSet[str]],
             exact: bool) -> List[str]:
    needed = set(found.needed)
    refused = []
    extra = sorted(needed - allowed) if allowed is not None else []
    missing = sorted(allowed - needed) if allowed is not None and exact else []
    if extra:
        refused.append(f"{path} needs {', '.join(extra)}, beyond its measured libraries")
    if missing:
        refused.append(f"{path} no longer needs {', '.join(missing)}, of its measured libraries")
    if found.glibc > GLIBC_CEILING:
        refused.append(f"{path} needs GLIBC_{dotted(found.glibc)}, above "
                       f"GLIBC_{dotted(GLIBC_CEILING)}")
    return refused


def require_linux_imports(entry: Path, window: Path, others: Iterable[Path]) -> None:
    audited = [(entry, ENTRY_NEEDED, False), (window, WINDOW_NEEDED, True),
               *((other, None, False) for other in others)]
    refused = []
    for path, allowed, exact in audited:
        refused += refusals(path, read_imports(path), allowed, exact)
    if refused:
        raise ImportsError("\n".join(refused))
