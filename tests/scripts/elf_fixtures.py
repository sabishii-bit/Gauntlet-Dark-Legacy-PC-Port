from __future__ import annotations

from pathlib import Path
import sys
from typing import Optional, Sequence, Tuple

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import elf_imports

IDENT = elf_imports.ELF_MAGIC + bytes([elf_imports.ELF_CLASS_64, elf_imports.ELF_LITTLE_ENDIAN,
                                       1]) + bytes(9)
ET_DYN = 3
SHT_STRTAB = 3
ALIGNMENT = 8
Versions = Sequence[Tuple[str, Sequence[str]]]


def aligned(data: bytearray) -> int:
    data.extend(bytes(-len(data) % ALIGNMENT))
    return len(data)


def elf_image(needed: Sequence[str], versions: Versions = (), machine: int = 62,
              ident: bytes = IDENT, runpath: Optional[str] = None, rpath: Optional[str] = None,
              payload: bytes = b"") -> bytes:
    strings = bytearray(b"\0")

    def string(text: str) -> int:
        strings.extend(text.encode("ascii") + b"\0")
        return len(strings) - len(text) - 1

    tagged = [(elf_imports.DT_NEEDED, name) for name in needed]
    tagged += [(tag, value) for tag, value in ((elf_imports.DT_RUNPATH, runpath),
                                              (elf_imports.DT_RPATH, rpath)) if value is not None]
    dynamic = b"".join(elf_imports.DYNAMIC_ENTRY.pack(tag, string(value))
                       for tag, value in tagged) + elf_imports.DYNAMIC_ENTRY.pack(
                           elf_imports.DT_NULL, 0)
    needs = bytearray()
    for index, (library, names) in enumerate(versions):
        length = elf_imports.VERSION_NEED.size + elf_imports.VERSION_NEED_AUX.size * len(names)
        following = 0 if index == len(versions) - 1 else length
        needs += elf_imports.VERSION_NEED.pack(1, len(names), string(library),
                                               elf_imports.VERSION_NEED.size, following)
        for position, name in enumerate(names):
            step = 0 if position == len(names) - 1 else elf_imports.VERSION_NEED_AUX.size
            needs += elf_imports.VERSION_NEED_AUX.pack(0, 0, 2 + position, string(name), step)
    image = bytearray(elf_imports.ELF_HEADER.size)
    tables = []
    for kind, data, link, info in ((SHT_STRTAB, bytes(strings), 0, 0),
                                   (elf_imports.SHT_DYNAMIC, dynamic, 1, 0),
                                   (elf_imports.SHT_GNU_VERNEED, bytes(needs), 1, len(versions))):
        tables.append((kind, aligned(image), len(data), link, info))
        image += data
    image += payload
    headers = aligned(image)
    image += bytes(elf_imports.SECTION_HEADER.size)
    for kind, offset, size, link, info in tables:
        image += elf_imports.SECTION_HEADER.pack(0, kind, 0, 0, offset, size, link, info, 1, 0)
    image[:elf_imports.ELF_HEADER.size] = elf_imports.ELF_HEADER.pack(
        ident, ET_DYN, machine, 1, 0, 0, headers, 0, elf_imports.ELF_HEADER.size, 0, 0,
        elf_imports.SECTION_HEADER.size, len(tables) + 1, 0)
    return bytes(image)
