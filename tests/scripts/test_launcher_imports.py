from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from typing import List, Sequence, Tuple
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import elf_imports

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                     .read_text(encoding="utf-8"))
LAUNCHER_VARIABLE = "GDL_LAUNCHER_BIN"
WINDOW_NAME = "gdl-launcher"
IDENT = elf_imports.ELF_MAGIC + bytes([elf_imports.ELF_CLASS_64, elf_imports.ELF_LITTLE_ENDIAN,
                                       1]) + bytes(9)
ET_DYN = 3
SHT_STRTAB = 3
ALIGNMENT = 8
LIBC = "libc.so.6"
WEBKIT = "libwebkit2gtk-4.1.so.0"
Versions = Sequence[Tuple[str, Sequence[str]]]


def aligned(data: bytearray) -> int:
    data.extend(bytes(-len(data) % ALIGNMENT))
    return len(data)


def elf_image(needed: Sequence[str], versions: Versions = (), machine: int = 62,
              ident: bytes = IDENT) -> bytes:
    strings = bytearray(b"\0")

    def string(text: str) -> int:
        strings.extend(text.encode("ascii") + b"\0")
        return len(strings) - len(text) - 1

    dynamic = b"".join(elf_imports.DYNAMIC_ENTRY.pack(elf_imports.DT_NEEDED, string(name))
                       for name in needed) + elf_imports.DYNAMIC_ENTRY.pack(elf_imports.DT_NULL, 0)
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
    headers = aligned(image)
    image += bytes(elf_imports.SECTION_HEADER.size)
    for kind, offset, size, link, info in tables:
        image += elf_imports.SECTION_HEADER.pack(0, kind, 0, 0, offset, size, link, info, 1, 0)
    image[:elf_imports.ELF_HEADER.size] = elf_imports.ELF_HEADER.pack(
        ident, ET_DYN, machine, 1, 0, 0, headers, 0, elf_imports.ELF_HEADER.size, 0, 0,
        elf_imports.SECTION_HEADER.size, len(tables) + 1, 0)
    return bytes(image)


def glibc(*versions: str) -> Versions:
    return [(LIBC, [f"GLIBC_{version}" for version in versions])]


class ImportsTestCase(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def written(self, name: str, data: bytes) -> Path:
        path = self.root / name
        path.write_bytes(data)
        return path

    def programs(self, entry: Sequence[str] = (LIBC,), window: Sequence[str] = (),
                 versions: Versions = glibc("2.2.5", "2.39")) -> Tuple[Path, Path]:
        return (self.written("gdl-launcher-headless", elf_image(entry, versions)),
                self.written(WINDOW_NAME, elf_image(window or sorted(elf_imports.WINDOW_NEEDED),
                                                    versions)))

    def refused(self, entry: Path, window: Path, others: Sequence[Path] = ()) -> str:
        with self.assertRaises(elf_imports.ImportsError) as raised:
            elf_imports.require_linux_imports(entry, window, others)
        return str(raised.exception)


class ReaderTests(ImportsTestCase):
    def test_the_reader_finds_every_needed_library_in_order_and_the_highest_glibc(self):
        versions = [(LIBC, ["GLIBC_2.2.5", "GLIBC_2.34", "GLIBC_PRIVATE", "GLIBC_ABI_DT_RELR"]),
                    ("libstdc++.so.6", ["GLIBCXX_3.4.32", "CXXABI_1.3"]),
                    ("libm.so.6", ["GLIBC_2.29", "GLIBC_2.38"])]
        path = self.written("program", elf_image(["libm.so.6", LIBC, "libstdc++.so.6"], versions))
        self.assertEqual(elf_imports.read_imports(path),
                         (("libm.so.6", LIBC, "libstdc++.so.6"), (2, 38)))

    def test_versions_are_ordered_by_their_numbers(self):
        path = self.written("program", elf_image([LIBC], glibc("2.4", "2.39", "2.10")))
        self.assertEqual(elf_imports.read_imports(path).glibc, (2, 39))
        self.assertGreater(elf_imports.highest_glibc(["GLIBC_2.40"]), elf_imports.GLIBC_CEILING)
        self.assertEqual(elf_imports.highest_glibc(["GLIBC_2.2.5", "GLIBC_2.3"]), (2, 3))

    def test_a_program_without_version_needs_needs_no_glibc(self):
        path = self.written("program", elf_image([LIBC]))
        self.assertEqual(elf_imports.read_imports(path), ((LIBC,), ()))

    def test_a_file_that_is_no_x86_64_elf64_program_is_refused_by_name(self):
        image = bytearray(elf_image([LIBC], glibc("2.34")))
        past_end = bytearray(image)
        struct.pack_into("<Q", past_end, 40, len(image))
        wrong_string = elf_image([LIBC], glibc("2.34")).replace(
            elf_imports.DYNAMIC_ENTRY.pack(elf_imports.DT_NEEDED, 1),
            elf_imports.DYNAMIC_ENTRY.pack(elf_imports.DT_NEEDED, 1 << 20))
        no_sections = bytearray(image)
        struct.pack_into("<H", no_sections, 60, 0)
        cases = {
            "pe": bytes.fromhex(VECTORS["programs"]["pe"]),
            "short": image[:40],
            "elf32": elf_image([LIBC], ident=IDENT[:4] + b"\x01" + IDENT[5:]),
            "big-endian": elf_image([LIBC], ident=IDENT[:5] + b"\x02" + IDENT[6:]),
            "arm64": elf_image([LIBC], machine=183),
            "no-sections": bytes(no_sections),
            "past-end": bytes(past_end),
            "string": wrong_string,
        }
        for name, data in cases.items():
            with self.subTest(case=name):
                path = self.written(name, data)
                with self.assertRaises(elf_imports.ImportsError) as raised:
                    elf_imports.read_imports(path)
                self.assertIn(str(path), str(raised.exception))
                self.assertIsInstance(raised.exception, ValueError)


class AuditTests(ImportsTestCase):
    def test_measured_programs_and_others_within_the_ceiling_pass(self):
        entry, window = self.programs(entry=sorted(elf_imports.ENTRY_NEEDED))
        other = self.written("libstdc++.so.6",
                             elf_image(["libm.so.6", LIBC, "libunlisted.so.1"],
                                       glibc("2.38", "2.39")))
        elf_imports.require_linux_imports(entry, window, [other])
        entry, window = self.programs(entry=[LIBC], versions=())
        elf_imports.require_linux_imports(entry, window, [])

    def test_an_entry_library_beyond_the_measured_ones_is_refused(self):
        entry, window = self.programs(entry=[LIBC, WEBKIT])
        message = self.refused(entry, window)
        self.assertEqual(message, f"{entry} needs {WEBKIT}, beyond its measured libraries")

    def test_the_window_needs_exactly_its_measured_libraries(self):
        listed = sorted(elf_imports.WINDOW_NEEDED)
        entry, window = self.programs(window=[*listed, "libnotify.so.4"])
        self.assertEqual(self.refused(entry, window),
                         f"{window} needs libnotify.so.4, beyond its measured libraries")
        entry, window = self.programs(window=[name for name in listed if name != WEBKIT])
        self.assertEqual(self.refused(entry, window),
                         f"{window} no longer needs {WEBKIT}, of its measured libraries")

    def test_glibc_240_is_refused_in_every_file_given(self):
        newer = elf_image([LIBC], glibc("2.2.5", "2.40"))
        for index in range(3):
            with self.subTest(file=index):
                entry, window = self.programs()
                other = self.written("gauntlet", elf_image([LIBC], glibc("2.39")))
                audited = [entry, window, other]
                audited[index].write_bytes(newer if index != 1 else elf_image(
                    sorted(elf_imports.WINDOW_NEEDED), glibc("2.40")))
                self.assertEqual(self.refused(entry, window, [other]),
                                 f"{audited[index]} needs GLIBC_2.40, above GLIBC_2.39")

    def test_every_refusal_is_reported_together(self):
        entry, window = self.programs(entry=[LIBC, WEBKIT], versions=glibc("2.2.5", "2.40"))
        window.write_bytes(elf_image([LIBC], glibc("2.34")))
        other = self.written("libgcc_s.so.1", elf_image([LIBC], glibc("2.41")))
        missing = ", ".join(sorted(elf_imports.WINDOW_NEEDED - {LIBC}))
        self.assertEqual(self.refused(entry, window, [other]).splitlines(), [
            f"{entry} needs {WEBKIT}, beyond its measured libraries",
            f"{entry} needs GLIBC_2.40, above GLIBC_2.39",
            f"{window} no longer needs {missing}, of its measured libraries",
            f"{other} needs GLIBC_2.41, above GLIBC_2.39"])

    def test_an_unreadable_file_stops_the_audit(self):
        entry, window = self.programs()
        other = self.written("gauntlet", b"not a program")
        self.assertIn(str(other), self.refused(entry, window, [other]))


def readelf_needed(program: Path) -> List[str]:
    listing = subprocess.run(["readelf", "-d", "-W", str(program)], capture_output=True,
                             text=True, check=True).stdout
    return re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", listing)


def readelf_versions(program: Path) -> List[str]:
    listing = subprocess.run(["readelf", "-V", "-W", str(program)], capture_output=True,
                             text=True, check=True).stdout
    return re.findall(r"Name: (GLIBC_\S+)", listing)


@unittest.skipUnless(sys.platform.startswith("linux"), "the import audit reads Linux programs")
class BuiltProgramImportsTests(unittest.TestCase):
    def setUp(self) -> None:
        if LAUNCHER_VARIABLE not in os.environ:
            self.skipTest(f"{LAUNCHER_VARIABLE} names no built launcher")
        self.headless = ROOT / os.environ[LAUNCHER_VARIABLE]
        self.assertTrue(self.headless.is_file(), self.headless)
        self.window = self.headless.parent / WINDOW_NAME

    def built_window(self) -> Path:
        if not self.window.is_file():
            self.skipTest(f"no window program beside {self.headless}")
        return self.window

    def test_the_entry_needs_only_its_measured_libraries_and_glibc_239(self):
        found = elf_imports.read_imports(self.headless)
        self.assertLessEqual(set(found.needed), elf_imports.ENTRY_NEEDED)
        self.assertLessEqual(found.glibc, elf_imports.GLIBC_CEILING)

    def test_the_window_needs_exactly_its_measured_libraries_and_glibc_239(self):
        window = self.built_window()
        found = elf_imports.read_imports(window)
        self.assertEqual(set(found.needed), elf_imports.WINDOW_NEEDED)
        self.assertLessEqual(found.glibc, elf_imports.GLIBC_CEILING)
        elf_imports.require_linux_imports(self.headless, window, [])

    def test_the_reader_agrees_with_readelf(self):
        if shutil.which("readelf") is None:
            self.skipTest("readelf is not installed")
        programs = [self.headless, *([self.window] if self.window.is_file() else [])]
        for program in programs:
            with self.subTest(program=program.name):
                found = elf_imports.read_imports(program)
                self.assertEqual(list(found.needed), readelf_needed(program))
                self.assertEqual(found.glibc,
                                 elf_imports.highest_glibc(readelf_versions(program)))


if __name__ == "__main__":
    unittest.main()
