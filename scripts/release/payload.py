"""The launcher file's section table, for the release scripts: append the runtime to a built
launcher and read it back, as the launcher itself reads its file
(src/launcher/crates/gdl-install/src/sections/).

    python scripts/release/payload.py append <program> <output> --section NAME=PATH [...]
    python scripts/release/payload.py read <launcher file>

A launcher file is its program; then each section's bytes, the first where the program ends by its
own headers and each other where the one before it ends; then a table of compact JSON that lists
them, padded with spaces so that the file's length is a multiple of 8; then a trailer of 48 bytes:
the table's length in 8 little-endian bytes, its SHA-256 digest and GDLSECT1. A signer appends its
certificate table after all of that, so a launcher file is signed once its sections are in place;
the reader finds the trailer before the certificate table, and up to 7 zero bytes may lie between
them, which a signer pads the file with and removing the signature leaves behind.

The reader holds a file to every rule the launcher holds it to and names the rule it breaks as the
launcher names it; the writer refuses what the reader would refuse.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, suppress
from dataclasses import dataclass
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import shutil
import sys
import tarfile
import tempfile
import time
from typing import BinaryIO, Callable, Iterator, Sequence, TypeVar
import zipfile
import zlib

MAGIC = b"GDLSECT1"
TRAILER_LEN = 48
MAX_TABLE_LEN = 64 << 10
MAX_SECTION_LEN = 2 << 30
MAX_SECTION_NAME = 64
MAX_CERT_PADDING = 7
CERT_ALIGNMENT = 8
TABLE_SCHEMA = 1
BLOCK = 1 << 20
U64_MAX = (1 << 64) - 1
RUNTIME_SECTION = "runtime.zip"
WINDOW_SECTION = "launcher"
WINDOW_BUNDLE_SECTION = "window.zip"

# Where the trailer keeps the table's length, in 8 little-endian bytes, and its SHA-256 digest.
TABLE_LEN_FIELD = 8
TABLE_DIGEST = slice(TABLE_LEN_FIELD, TABLE_LEN_FIELD + 32)

# What pads the table: spaces, which JSON allows after a value.
TABLE_PADDING = b" "

# The deepest nesting of arrays and objects the launcher's JSON reader takes, the table's own object
# counted: one more is refused.
MAX_JSON_DEPTH = 127

# The release record a runtime carries at its top, and the most bytes it may hold.
BUILD_INFO = "build-info.json"
MAX_BUILD_INFO_LEN = 4 << 20

# The header both programs begin with: a PE's DOS header, an ELF header.
HEADER_LEN = 64

# A PE: the DOS header's magic and where it keeps the PE signature's offset; the signature, then
# the COFF header, then the optional header.
IMAGE_DOS_SIGNATURE = b"MZ"
E_LFANEW_AT = 0x3C
IMAGE_NT_SIGNATURE = b"PE\0\0"
COFF_HEADER_LEN = 24
NUMBER_OF_SECTIONS_AT = 6
POINTER_TO_SYMBOL_TABLE_AT = 12
NUMBER_OF_SYMBOLS_AT = 16
SIZE_OF_OPTIONAL_HEADER_AT = 20
MAX_OPTIONAL_HEADER = 4096
# Where each kind of optional header keeps its number of data directories, which follow it.
DIRECTORY_COUNT_AT = {0x10B: 92, 0x20B: 108}
DIRECTORY_COUNT_LEN = 4
SIZE_OF_HEADERS_AT = 60
DATA_DIRECTORY_LEN = 8
# The certificate table's data directory, whose address is a file offset.
SECURITY_DIRECTORY = 4
SECTION_HEADER_LEN = 40
SIZE_OF_RAW_DATA_AT = 16
POINTER_TO_RAW_DATA_AT = 20
COFF_SYMBOL_LEN = 18
# The string table after the COFF symbols begins with its length, itself included: it takes at least
# those 4 bytes, even when the field gives less.
STRING_TABLE_LEN_FIELD = 4

# An x86-64 ELF64 little-endian program and where its header keeps its tables.
ELFMAG = b"\x7fELF"
EI_CLASS = 4
ELFCLASS64 = 2
EI_DATA = 5
ELFDATA2LSB = 1
E_MACHINE_AT = 18
EM_X86_64 = 62
E_PHOFF_AT = 32
E_SHOFF_AT = 40
E_PHENTSIZE_AT = 54
E_PHNUM_AT = 56
E_SHENTSIZE_AT = 58
E_SHNUM_AT = 60
PROGRAM_HEADER_LEN = 56
ELF_SECTION_HEADER_LEN = 64
# A count of program headers that means the true count lies in the first section header.
PN_XNUM = 0xFFFF
P_OFFSET_AT = 8
P_FILESZ_AT = 32
SH_TYPE_AT = 4
SH_OFFSET_AT = 24
SH_SIZE_AT = 32
# A section that takes no bytes of the file, such as .bss.
SHT_NOBITS = 8

DIGEST_CHARACTERS = frozenset("0123456789abcdef")
SHA256_HEX_LEN = 64

NUMBER = r"(?:0|[1-9][0-9]*)"
IDENTIFIER = rf"(?:{NUMBER}|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
SEMVER = re.compile(
    rf"(?P<major>{NUMBER})\.(?P<minor>{NUMBER})\.(?P<patch>{NUMBER})"
    rf"(?:-(?P<prerelease>{IDENTIFIER}(?:\.{IDENTIFIER})*))?"
    r"(?:\+(?P<build>[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?")
TAG_PREFIX = "v"

LOCK_RETRY_SECONDS = 8
LOCK_RETRY_PAUSE = 0.2

ASSET_STEM = "GauntletDarkLegacy"
WINDOWS_PLATFORM = "windows-x64"
LINUX_PLATFORM = "linux-x64"
RELEASE_PLATFORMS = (WINDOWS_PLATFORM, LINUX_PLATFORM)
LAUNCHER = "-launcher"
LAUNCHER_SUFFIXES = {WINDOWS_PLATFORM: ".exe", LINUX_PLATFORM: ".tar.gz"}
CHECKSUMS_SUFFIX = ".sha256"
SIGNATURE_SUFFIX = ".sig"
LICENCES_SUFFIX = "-licenses.zip"
LAUNCHER_MODE = 0o755

Result = TypeVar("Result")


class SectionsError(ValueError):
    """A launcher file breaks the section table's rules; `rule` names the rule as the launcher
    does."""

    def __init__(self, rule: str, detail: str) -> None:
        super().__init__(detail)
        self.rule = rule
        self.detail = detail


@dataclass(frozen=True)
class Section:
    """One section of a launcher file, as its table lists it."""

    name: str
    offset: int
    size: int
    sha256: str


@dataclass(frozen=True)
class LauncherFile:
    """A launcher file's sections, found and their table checked: the file's length, where its
    program ends by its headers, where a signature's certificate table lies, and the sections."""

    length: int
    program_length: int
    certificates: tuple[int, int] | None
    sections: tuple[Section, ...]


def _read_exact(stream: BinaryIO, at: int, length: int) -> bytes:
    stream.seek(at)
    data = stream.read(length)
    if len(data) != length:
        raise SectionsError("io", "the launcher file cannot be read: it ends before "
                                  f"{at + length} bytes")
    return data


def _u16(data: bytes, at: int) -> int:
    return int.from_bytes(data[at:at + 2], "little")


def _u32(data: bytes, at: int) -> int:
    return int.from_bytes(data[at:at + 4], "little")


def _u64(data: bytes, at: int) -> int:
    return int.from_bytes(data[at:at + 8], "little")


def program_layout(stream: BinaryIO, length: int) -> tuple[int, tuple[int, int] | None]:
    """Where the program of `stream`, a file of `length` bytes, ends by its own headers, and where a
    PE's certificate table lies, as its offset and size: a PE ends at the furthest of its headers,
    its sections' data and its COFF symbol and string tables; an x86-64 ELF64 little-endian program
    at the furthest of its headers, its tables of headers and its segments' and sections' bytes."""
    if length < HEADER_LEN:
        raise SectionsError("unknownProgram", "not a PE or ELF program")
    header = _read_exact(stream, 0, HEADER_LEN)
    if header[:len(IMAGE_DOS_SIGNATURE)] == IMAGE_DOS_SIGNATURE:
        return _pe_layout(stream, length, header)
    if (header[:len(ELFMAG)] == ELFMAG and header[EI_CLASS] == ELFCLASS64
            and header[EI_DATA] == ELFDATA2LSB and _u16(header, E_MACHINE_AT) == EM_X86_64):
        return _elf_layout(stream, length, header), None
    raise SectionsError("unknownProgram", "not a PE or ELF program")


def _pe_layout(stream: BinaryIO, length: int, dos: bytes) -> tuple[int, tuple[int, int] | None]:
    signature = _u32(dos, E_LFANEW_AT)
    if signature + COFF_HEADER_LEN > length:
        raise SectionsError("unknownProgram", "not a PE or ELF program")
    coff = _read_exact(stream, signature, COFF_HEADER_LEN)
    if coff[:len(IMAGE_NT_SIGNATURE)] != IMAGE_NT_SIGNATURE:
        raise SectionsError("unknownProgram", "not a PE or ELF program")
    section_count = _u16(coff, NUMBER_OF_SECTIONS_AT)
    optional_len = _u16(coff, SIZE_OF_OPTIONAL_HEADER_AT)
    optional_at = signature + COFF_HEADER_LEN
    sections_at = optional_at + optional_len
    if (optional_len > MAX_OPTIONAL_HEADER
            or sections_at + section_count * SECTION_HEADER_LEN > length):
        raise SectionsError("peHeaders", "PE headers run past the file")
    optional = _read_exact(stream, optional_at, optional_len)
    count_at = DIRECTORY_COUNT_AT.get(_u16(optional, 0)) if len(optional) >= 2 else None
    if count_at is None:
        raise SectionsError("peHeaders", "unknown optional header magic")
    directories_at = count_at + DIRECTORY_COUNT_LEN
    if len(optional) < directories_at:
        raise SectionsError("peHeaders", "optional header too short")
    security = directories_at + SECURITY_DIRECTORY * DATA_DIRECTORY_LEN
    certificates = None
    if (_u32(optional, count_at) > SECURITY_DIRECTORY
            and len(optional) >= security + DATA_DIRECTORY_LEN):
        offset, size = _u32(optional, security), _u32(optional, security + 4)
        if size != 0:
            certificates = (offset, size)
    end = _u32(optional, SIZE_OF_HEADERS_AT)
    headers = _read_exact(stream, sections_at, section_count * SECTION_HEADER_LEN)
    for at in range(0, len(headers), SECTION_HEADER_LEN):
        raw_size = _u32(headers, at + SIZE_OF_RAW_DATA_AT)
        if raw_size != 0:
            end = max(end, _u32(headers, at + POINTER_TO_RAW_DATA_AT) + raw_size)
    symbols = _u32(coff, POINTER_TO_SYMBOL_TABLE_AT)
    if symbols != 0:
        strings_at = symbols + _u32(coff, NUMBER_OF_SYMBOLS_AT) * COFF_SYMBOL_LEN
        if strings_at + STRING_TABLE_LEN_FIELD > length:
            raise SectionsError("peHeaders", "the COFF symbol table runs past the file")
        field = _u32(_read_exact(stream, strings_at, STRING_TABLE_LEN_FIELD), 0)
        strings_end = strings_at + max(field, STRING_TABLE_LEN_FIELD)
        if strings_end > length:
            raise SectionsError("peHeaders", "the COFF string table runs past the file")
        end = max(end, strings_end)
    if end > length:
        raise SectionsError("peHeaders", "PE sections run past the file")
    return end, certificates


def _elf_layout(stream: BinaryIO, length: int, header: bytes) -> int:
    program_count = _u16(header, E_PHNUM_AT)
    section_count = _u16(header, E_SHNUM_AT)
    sections_at = _u64(header, E_SHOFF_AT)
    if program_count == PN_XNUM:
        raise SectionsError("elfHeaders", "the number of ELF program headers lies in the first "
                                          "section header")
    if section_count == 0 and sections_at != 0:
        raise SectionsError("elfHeaders", "the number of ELF section headers lies in the first "
                                          "section header")
    if ((program_count != 0 and _u16(header, E_PHENTSIZE_AT) != PROGRAM_HEADER_LEN)
            or (section_count != 0 and _u16(header, E_SHENTSIZE_AT) != ELF_SECTION_HEADER_LEN)):
        raise SectionsError("elfHeaders", "the ELF header entries are not of ELF64's lengths")
    programs, programs_end = _elf_table(stream, length, _u64(header, E_PHOFF_AT), program_count,
                                        PROGRAM_HEADER_LEN)
    sections, sections_end = _elf_table(stream, length, sections_at, section_count,
                                        ELF_SECTION_HEADER_LEN)
    end = max(HEADER_LEN, programs_end, sections_end)
    for at in range(0, len(programs), PROGRAM_HEADER_LEN):
        end = max(end, _elf_range_end(_u64(programs, at + P_OFFSET_AT),
                                      _u64(programs, at + P_FILESZ_AT), length))
    for at in range(0, len(sections), ELF_SECTION_HEADER_LEN):
        if _u32(sections, at + SH_TYPE_AT) != SHT_NOBITS:
            end = max(end, _elf_range_end(_u64(sections, at + SH_OFFSET_AT),
                                          _u64(sections, at + SH_SIZE_AT), length))
    return end


def _elf_table(stream: BinaryIO, length: int, at: int, count: int,
               entry_len: int) -> tuple[bytes, int]:
    """The `count` headers of `entry_len` bytes at `at`, which must lie within the file, and where
    they end."""
    table_len = count * entry_len
    end = _elf_range_end(at, table_len, length)
    return (_read_exact(stream, at, table_len) if table_len else b""), end


def _elf_range_end(offset: int, size: int, length: int) -> int:
    end = offset + size
    if end > length:
        raise SectionsError("elfHeaders", "ELF ranges run past the file")
    return end


def _trailer_start(stream: BinaryIO, length: int, program_end: int,
                   certificates: tuple[int, int] | None) -> int | None:
    """Where the trailer starts, the certificate table held to its rules: before the certificate
    table, or the file's end, and before the zeros that may come between; None without one."""
    if certificates is None:
        data_end = length
    else:
        offset, size = certificates
        if offset % CERT_ALIGNMENT != 0:
            raise SectionsError("certificatesUnaligned",
                                "the certificate table is not quadword-aligned")
        if offset + size != length:
            raise SectionsError("certificatesNotAtEnd",
                                "the certificate table does not end the file")
        if offset < program_end:
            raise SectionsError("certificatesInsideImage",
                                "the certificate table starts inside the image")
        data_end = offset
    # Zeros among the last few bytes are padding, never the trailer's: its last byte is not zero.
    probe = min(MAX_CERT_PADDING, data_end - program_end)
    tail = _read_exact(stream, data_end - probe, probe)
    trailer_start = data_end - (len(tail) - len(tail.rstrip(b"\0"))) - TRAILER_LEN
    if trailer_start < program_end:
        return None
    if _read_exact(stream, trailer_start + TRAILER_LEN - len(MAGIC), len(MAGIC)) != MAGIC:
        return None
    return trailer_start


def _refuse_constant(name: str) -> None:
    raise ValueError(f"{name} is not JSON")


def _finite_float(text: str) -> float:
    value = float(text)
    if math.isinf(value):
        raise ValueError(f"number out of range: {text}")
    return value


def _json_integer(text: str) -> int | float:
    """An integer as the launcher's reader takes it: -0 as the float it reads it as, which is no
    unsigned integer, and one past a float's range refused."""
    value = int(text)
    if value == 0 and text.startswith("-"):
        return -0.0
    try:
        float(value)
    except OverflowError:
        raise ValueError(f"number out of range: {text}") from None
    return value


def _check_parsed(value: object) -> None:
    """Refuses what the launcher's reader refuses that Python's parser takes: arrays and objects
    nested deeper than MAX_JSON_DEPTH, and a string that holds an unpaired surrogate."""
    stack = [(value, 1)]
    while stack:
        item, depth = stack.pop()
        if isinstance(item, (dict, list)):
            if depth > MAX_JSON_DEPTH:
                raise ValueError(f"nested deeper than {MAX_JSON_DEPTH}")
            if isinstance(item, dict):
                for key in item:
                    key.encode("utf-8")
            children = item.values() if isinstance(item, dict) else item
            stack.extend((child, depth + 1) for child in children)
        elif isinstance(item, str):
            item.encode("utf-8")


def _strict_json(text: bytes) -> object:
    """`text` read as UTF-8 JSON as the launcher's reader reads it, refusing with ValueError or
    RecursionError what that reader refuses and Python's parser would take."""
    value = json.loads(text.decode("utf-8"), parse_constant=_refuse_constant,
                       parse_float=_finite_float, parse_int=_json_integer)
    _check_parsed(value)
    return value


def _table_json(detail: str) -> SectionsError:
    return SectionsError("tableJson", f"table JSON: {detail}")


def _unsigned(table: dict, key: str) -> int:
    value = table.get(key)
    if type(value) is not int or not 0 <= value <= U64_MAX:
        raise _table_json(f"{json.dumps(key)} is not an unsigned integer")
    return value


def _text(table: dict, key: str) -> str:
    value = table.get(key)
    if not isinstance(value, str):
        raise _table_json(f"{json.dumps(key)} is not a string")
    return value


def _parse_table(table: bytes) -> tuple[int, list[tuple[str, int, int, str]]]:
    """The table's JSON: an object of schema TABLE_SCHEMA, its schema judged before anything else it
    holds, with the program's length and each section's name, offset, size and digest text. Keys it
    does not know are left alone."""
    try:
        value = _strict_json(table)
    except (ValueError, RecursionError) as error:
        raise _table_json(str(error)) from None
    if not isinstance(value, dict):
        raise _table_json("the table is not a JSON object")
    schema = _unsigned(value, "schema")
    if schema != TABLE_SCHEMA:
        raise SectionsError("schema", f"table schema {schema} is not {TABLE_SCHEMA}")
    program_length = _unsigned(value, "programLength")
    entries = value.get("sections")
    if not isinstance(entries, list):
        raise _table_json('"sections" is not an array')
    listed = []
    for entry in entries:
        if not isinstance(entry, dict):
            raise _table_json("a section is not a JSON object")
        listed.append((_text(entry, "name"), _unsigned(entry, "offset"), _unsigned(entry, "size"),
                       _text(entry, "sha256")))
    return program_length, listed


def _is_section_name(name: str) -> bool:
    return 1 <= len(name) <= MAX_SECTION_NAME and all(" " <= character <= "~" for character in name)


def _quoted(name: str) -> str:
    return json.dumps(name, ensure_ascii=False)


def _place(listed: list[tuple[str, int, int, str]], program_end: int,
           table_start: int) -> tuple[Section, ...]:
    """The sections held to the rules, in order: each named as a section may be and as no other is,
    with a digest of lower-case hexadecimal, at most MAX_SECTION_LEN bytes, starting where the
    program or the section before it ends and ending before the table; the table right after the
    last."""
    sections: list[Section] = []
    end = program_end
    for name, offset, size, sha256 in listed:
        if any(section.name == name for section in sections) or not _is_section_name(name):
            raise SectionsError("sectionName", f"section name {_quoted(name)} is empty, too long, "
                                               "not printable ASCII or repeated")
        if len(sha256) != SHA256_HEX_LEN or not DIGEST_CHARACTERS.issuperset(sha256):
            raise SectionsError("sectionDigestText", f"section {_quoted(name)}: bad sha256")
        if size > MAX_SECTION_LEN:
            raise SectionsError("sectionTooLarge", f"section {_quoted(name)} is larger than 2 GiB")
        if offset != end:
            raise SectionsError("sectionPlace", f"section {_quoted(name)} at [{offset}, +{size}) "
                                                "does not start where the program or the section "
                                                "before it ends")
        if offset + size > table_start:
            raise SectionsError("sectionPlace", f"section {_quoted(name)} at [{offset}, +{size}) "
                                                "overlaps the table")
        end = offset + size
        sections.append(Section(name, offset, size, sha256))
    if end != table_start:
        raise SectionsError("tableNotAfterSections",
                            "the table does not start where the last section ends")
    return tuple(sections)


def _locate(stream: BinaryIO, length: int) -> LauncherFile | None:
    """The sections `stream`, a file of `length` bytes, carries after its program, their table held
    to its rules; None for a program that carries none."""
    program_end, certificates = program_layout(stream, length)
    trailer_start = _trailer_start(stream, length, program_end, certificates)
    if trailer_start is None:
        return None
    trailer = _read_exact(stream, trailer_start, TRAILER_LEN)
    table_len = int.from_bytes(trailer[:TABLE_LEN_FIELD], "little")
    if not 0 < table_len <= MAX_TABLE_LEN or table_len > trailer_start - program_end:
        raise SectionsError("tableLength", f"table length {table_len} out of bounds")
    table_start = trailer_start - table_len
    table = _read_exact(stream, table_start, table_len)
    if hashlib.sha256(table).digest() != trailer[TABLE_DIGEST]:
        raise SectionsError("tableHash", "the table's SHA-256 does not match the trailer")
    recorded, listed = _parse_table(table)
    if recorded != program_end:
        raise SectionsError("programLength", f"the table records program length {recorded}, the "
                                             f"program ends at {program_end}")
    sections = _place(listed, program_end, table_start)
    return LauncherFile(length, program_end, certificates, sections)


def _digest(stream: BinaryIO, offset: int, size: int) -> str:
    digest = hashlib.sha256()
    stream.seek(offset)
    left = size
    while left > 0:
        block = stream.read(min(BLOCK, left))
        if not block:
            raise SectionsError("io", "the launcher file cannot be read: it ends inside a section")
        digest.update(block)
        left -= len(block)
    return digest.hexdigest()


def read_sections(path: Path, verify: bool = True) -> LauncherFile:
    """The sections the launcher file at `path` carries, refused for the first rule it breaks; with
    `verify`, each section's bytes are read and held to its digest too."""
    try:
        with open(path, "rb") as stream:
            found = _locate(stream, os.fstat(stream.fileno()).st_size)
            if found is None:
                raise SectionsError("noSections", "the file carries no sections")
            if verify:
                for section in found.sections:
                    if _digest(stream, section.offset, section.size) != section.sha256:
                        raise SectionsError("sectionDigest",
                                            f"section {_quoted(section.name)}: SHA-256 mismatch")
            return found
    except OSError as error:
        raise SectionsError("io", f"the launcher file cannot be read: {error}") from None


def section_table(program_length: int, sections: Sequence[Section], residue: int = 0) -> bytes:
    """The table that lists `sections` after a program of `program_length` bytes, then its trailer:
    compact JSON with sorted keys, padded with spaces so that the file it ends is `residue` bytes
    past a multiple of 8. A launcher file is written at a residue of 0, so that a signature needs no
    padding before its certificate table; tests make the others, which a reader must take too."""
    if not 0 <= residue < CERT_ALIGNMENT:
        raise ValueError(f"a residue is a length modulo {CERT_ALIGNMENT}, not {residue}")
    entries = [{"name": section.name, "offset": section.offset, "size": section.size,
                "sha256": section.sha256} for section in sections]
    table = json.dumps({"schema": TABLE_SCHEMA, "programLength": program_length,
                        "sections": entries}, sort_keys=True, separators=(",", ":")).encode("utf-8")
    end = sections[-1].offset + sections[-1].size if sections else program_length
    table += TABLE_PADDING * ((residue - end - len(table) - TRAILER_LEN) % CERT_ALIGNMENT)
    if len(table) > MAX_TABLE_LEN:
        raise SectionsError("tableLength", f"table length {len(table)} out of bounds")
    return table_and_trailer(table)


def table_and_trailer(table: bytes) -> bytes:
    """`table` followed by its trailer: its length in 8 little-endian bytes, its SHA-256 digest and
    the magic."""
    length = len(table).to_bytes(TABLE_LEN_FIELD, "little")
    return table + length + hashlib.sha256(table).digest() + MAGIC


def _appendable(stream: BinaryIO, length: int) -> int:
    """Where the program of `stream` ends, refused unless the sections a reader finds would follow
    it: a signed program, one that already carries sections, and one with bytes past its headers'
    end are not appended to."""
    end, certificates = program_layout(stream, length)
    if certificates is not None:
        raise SectionsError("signed", "the program is signed: append its sections first, then "
                                      "sign the launcher file")
    if _trailer_start(stream, length, end, None) is not None:
        raise SectionsError("carriesSections", "the program already carries sections")
    if end != length:
        raise SectionsError("overlay", f"the program's headers end at {end}, before its {length} "
                                       "bytes")
    return end


def _copy_program(source: BinaryIO, target: BinaryIO, length: int) -> None:
    """Copies the `length` bytes the program was laid out from, in blocks."""
    source.seek(0)
    left = length
    while left > 0:
        block = source.read(min(BLOCK, left))
        if not block:
            raise SectionsError("io", f"the program ends before the {length} bytes it was laid "
                                      "out from")
        target.write(block)
        left -= len(block)


def _copy_section(name: str, source: BinaryIO, target: BinaryIO) -> tuple[int, str]:
    """Copies a section's bytes in blocks, refusing more than MAX_SECTION_LEN, and gives back how
    many it copied and their digest."""
    digest = hashlib.sha256()
    size = 0
    while True:
        block = source.read(BLOCK)
        if not block:
            return size, digest.hexdigest()
        size += len(block)
        if size > MAX_SECTION_LEN:
            raise SectionsError("sectionTooLarge", f"section {_quoted(name)} is larger than 2 GiB")
        digest.update(block)
        target.write(block)


def append_sections(program: Path, output: Path,
                    sections: Sequence[tuple[str, Path]]) -> LauncherFile:
    """Writes to `output`, a new file, the program at `program` followed by `sections` (each a name
    and the file that holds its bytes), their table and its trailer, as the launcher reads them
    back. Refuses a program the reader would not find the sections after, and a section or a table
    the reader would refuse; `output` is never left behind by a refusal or a failure."""
    names = [name for name, _ in sections]
    for at, name in enumerate(names):
        if not _is_section_name(name) or name in names[:at]:
            raise SectionsError("sectionName", f"section name {_quoted(name)} is empty, too long, "
                                               "not printable ASCII or repeated")
    with open(program, "rb") as source:
        length = os.fstat(source.fileno()).st_size
        program_end = _appendable(source, length)
        with open(output, "xb") as target:
            try:
                _copy_program(source, target, length)
                listed = []
                for name, path in sections:
                    with open(path, "rb") as data:
                        size, sha256 = _copy_section(name, data, target)
                    listed.append(Section(name, target.tell() - size, size, sha256))
                target.write(section_table(program_end, listed))
                written = target.tell()
                target.close()
                shutil.copymode(program, output)
            except BaseException:
                with suppress(OSError):
                    target.close()
                output.unlink()
                raise
    return LauncherFile(written, program_end, None, tuple(listed))


class _Window(io.RawIOBase):
    """The `size` bytes of `stream` from `offset`, read as a file of their own."""

    def __init__(self, stream: BinaryIO, offset: int, size: int) -> None:
        super().__init__()
        self._stream, self._offset, self._size, self._at = stream, offset, size, 0

    def readable(self) -> bool:
        return True

    def seekable(self) -> bool:
        return True

    def tell(self) -> int:
        return self._at

    def seek(self, offset: int, whence: int = io.SEEK_SET) -> int:
        base = {io.SEEK_SET: 0, io.SEEK_CUR: self._at, io.SEEK_END: self._size}[whence]
        if base + offset < 0:
            raise OSError("a seek before the section's start")
        self._at = base + offset
        return self._at

    def readinto(self, buffer) -> int:
        wanted = min(len(buffer), max(0, self._size - self._at))
        self._stream.seek(self._offset + self._at)
        data = self._stream.read(wanted)
        buffer[:len(data)] = data
        self._at += len(data)
        return len(data)


def runtime_build_info(path: Path) -> dict:
    """The release record `build-info.json` of the runtime the launcher file at `path` carries, its
    sections read and checked first."""
    return _runtime_record(path, read_sections(path))


def _runtime_record(path: Path, found: LauncherFile) -> dict:
    """The release record of the runtime section among `found`, the checked sections of the
    launcher file at `path`."""
    runtime = next((section for section in found.sections if section.name == RUNTIME_SECTION), None)
    if runtime is None:
        raise SectionsError("missingSection", f"no section {_quoted(RUNTIME_SECTION)}")
    try:
        with open(path, "rb") as stream, zipfile.ZipFile(
                _Window(stream, runtime.offset, runtime.size)) as archive:
            try:
                record = archive.getinfo(BUILD_INFO)
            except KeyError:
                raise SectionsError("incomplete", f"the runtime has no {BUILD_INFO}") from None
            if record.file_size > MAX_BUILD_INFO_LEN:
                raise SectionsError("buildInfoTooLarge", f"{BUILD_INFO} declares "
                                                         f"{record.file_size} bytes, more than "
                                                         f"{MAX_BUILD_INFO_LEN}")
            with archive.open(record) as member:
                try:
                    data = member.read(MAX_BUILD_INFO_LEN + 1)
                except (zipfile.BadZipFile, EOFError, zlib.error) as error:
                    raise SectionsError("damaged",
                                        f"the runtime's {BUILD_INFO} is damaged: {error}") from None
    except SectionsError:
        raise
    except (zipfile.BadZipFile, EOFError, ValueError) as error:
        # ValueError: a name the archive flags as UTF-8 that is not.
        raise SectionsError("archive", f"the runtime is not a zip archive: {error}") from None
    except NotImplementedError as error:
        raise SectionsError("method",
                            f"the runtime's {BUILD_INFO} cannot be read: {error}") from None
    except RuntimeError as error:
        raise SectionsError("encrypted",
                            f"the runtime's {BUILD_INFO} is encrypted: {error}") from None
    except OSError as error:
        raise SectionsError("io", f"the launcher file cannot be read: {error}") from None
    if len(data) > MAX_BUILD_INFO_LEN:
        raise SectionsError("buildInfoTooLarge",
                            f"{BUILD_INFO} holds more than {MAX_BUILD_INFO_LEN} bytes")
    try:
        record = _strict_json(data)
    except (ValueError, RecursionError) as error:
        raise SectionsError("buildInfo", f"{BUILD_INFO} is not JSON: {error}") from None
    if not isinstance(record, dict):
        raise SectionsError("buildInfo", f"{BUILD_INFO} is not a JSON object")
    return record


def version_order(value: object) -> tuple | None:
    if not isinstance(value, str):
        return None
    value = value.removeprefix(TAG_PREFIX)
    match = SEMVER.fullmatch(value)
    if not match:
        return None
    prerelease = match["prerelease"]
    identifiers = tuple((0, int(part)) if part.isdigit() else (1, part)
                        for part in prerelease.split(".")) if prerelease is not None else ()
    return (*(int(match[key]) for key in ("major", "minor", "patch")),
            prerelease is None, identifiers)


def is_prerelease(value: str) -> bool:
    order = version_order(value)
    if order is None:
        raise ValueError("Invalid semantic version")
    return not order[3]


def retry_locked(operation: Callable[[], Result]) -> Result:
    deadline = time.monotonic() + LOCK_RETRY_SECONDS
    while True:
        try:
            return operation()
        except PermissionError:
            if os.name != "nt" or time.monotonic() >= deadline:
                raise
            time.sleep(LOCK_RETRY_PAUSE)


@contextmanager
def temporary_directory(parent: Path, prefix: str) -> Iterator[Path]:
    temporary = tempfile.TemporaryDirectory(prefix=prefix, dir=parent)
    try:
        yield Path(temporary.name)
    finally:
        retry_locked(temporary.cleanup)


def asset_stem(version: str, platform: str) -> str:
    return f"{ASSET_STEM}-{version}-{platform}"


def launcher_asset(version: str, platform: str) -> str:
    return asset_stem(version, platform) + LAUNCHER + LAUNCHER_SUFFIXES[platform]


def linux_member(version: str) -> str:
    return asset_stem(version, LINUX_PLATFORM) + LAUNCHER


def checksums_asset(version: str, platform: str) -> str:
    return asset_stem(version, platform) + CHECKSUMS_SUFFIX


def signature_asset(version: str, platform: str) -> str:
    return checksums_asset(version, platform) + SIGNATURE_SUFFIX


def licences_asset(version: str, platform: str) -> str:
    return asset_stem(version, platform) + LICENCES_SUFFIX


def linux_asset(launcher: Path, version: str, output: Path) -> Path:
    member = tarfile.TarInfo(linux_member(version))
    member.size = Path(launcher).stat().st_size
    member.mode = LAUNCHER_MODE
    with open(launcher, "rb") as data, tarfile.open(output, "x:gz") as archive:
        archive.addfile(member, data)
    return Path(output)


def _section_line(section: Section) -> str:
    return f"section: {section.name} {section.offset} {section.size} {section.sha256}"


def _named_section(text: str) -> tuple[str, Path]:
    name, separator, path = text.partition("=")
    if not separator or not path:
        raise argparse.ArgumentTypeError(f"{text!r} is not NAME=PATH")
    return name, Path(path)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    append = commands.add_parser("append", help="append sections to a built launcher program")
    append.add_argument("program", type=Path)
    append.add_argument("output", type=Path)
    append.add_argument("--section", dest="sections", action="append", required=True,
                        type=_named_section, metavar="NAME=PATH")
    read = commands.add_parser("read", help="read a launcher file's sections and its runtime")
    read.add_argument("file", type=Path)
    arguments = parser.parse_args(argv)
    try:
        if arguments.command == "append":
            written = append_sections(arguments.program, arguments.output, arguments.sections)
            print(f"length: {written.length}")
            for section in written.sections:
                print(_section_line(section))
        else:
            found = read_sections(arguments.file)
            record = _runtime_record(arguments.file, found)
            print(f"programLength: {found.program_length}")
            for section in found.sections:
                print(_section_line(section))
            for key in ("version", "platform", "executable"):
                print(f"{key}: {record.get(key)}")
    except SectionsError as error:
        print(f"error: {error.rule}: {error.detail}", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"error: io: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
