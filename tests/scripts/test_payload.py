"""The release scripts' launcher file writer and reader keep to the launcher's own rules.

payload.py appends the runtime to a built launcher program and reads a launcher file back as the
launcher reads its own (src/launcher/crates/gdl-install/src/sections/). Both are held here to the
shared cases of tests/scripts/data/launcher/sections-vectors.json, which the launcher's tests read
too: each case's recipe builds the same file in either language, and both readers give the same
answer. The programs are the launcher tests' tiny PE and ELF program, whose headers alone say where
they end; nothing here is ever run.
"""

from __future__ import annotations

import contextlib
import errno
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import payload

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                     .read_text(encoding="utf-8"))
PROGRAMS = {kind: bytes.fromhex(text) for kind, text in VECTORS["programs"].items()}
PE, ELF = PROGRAMS["pe"], PROGRAMS["elf"]

SEMVER_VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "semver-vectors.json")
                            .read_text(encoding="utf-8"))
VALID_VERSIONS = tuple(SEMVER_VECTORS["strict"]["valid"])
INVALID_VERSIONS = tuple(SEMVER_VECTORS["strict"]["invalid"])
ALPHA_TAGS = (*SEMVER_VECTORS["betaBoundary"]["below"], *SEMVER_VECTORS["betaBoundary"]["above"])

FIRST_BETA = "1.0.0-beta"
NEW_LINE_NAMES = {
    FIRST_BETA: (
        "GauntletDarkLegacy-1.0.0-beta-windows-x64-launcher.exe",
        "GauntletDarkLegacy-1.0.0-beta-windows-x64.sha256",
        "GauntletDarkLegacy-1.0.0-beta-windows-x64.sha256.sig",
        "GauntletDarkLegacy-1.0.0-beta-windows-x64-licenses.zip",
        "GauntletDarkLegacy-1.0.0-beta-linux-x64-launcher.tar.gz",
        "GauntletDarkLegacy-1.0.0-beta-linux-x64.sha256",
        "GauntletDarkLegacy-1.0.0-beta-linux-x64.sha256.sig",
        "GauntletDarkLegacy-1.0.0-beta-linux-x64-licenses.zip",
        "GauntletDarkLegacy-1.0.0-beta-linux-x64-launcher",
    ),
    "1.0.0+build.1": (
        "GauntletDarkLegacy-1.0.0+build.1-windows-x64-launcher.exe",
        "GauntletDarkLegacy-1.0.0+build.1-windows-x64.sha256",
        "GauntletDarkLegacy-1.0.0+build.1-windows-x64.sha256.sig",
        "GauntletDarkLegacy-1.0.0+build.1-windows-x64-licenses.zip",
        "GauntletDarkLegacy-1.0.0+build.1-linux-x64-launcher.tar.gz",
        "GauntletDarkLegacy-1.0.0+build.1-linux-x64.sha256",
        "GauntletDarkLegacy-1.0.0+build.1-linux-x64.sha256.sig",
        "GauntletDarkLegacy-1.0.0+build.1-linux-x64-licenses.zip",
        "GauntletDarkLegacy-1.0.0+build.1-linux-x64-launcher",
    ),
}
PLATFORMS = ("windows-x64", "linux-x64")
ALPHA_SUFFIXES = ("-runtime.zip", "-setup.exe", "-setup.tar.gz", "-setup.sha256",
                  "-setup-licenses.zip")

# Where the tiny PE and the tiny ELF program end.
PE_END, ELF_END = 0x400, 0x280

# The fields a case may carry, and an edit: a field outside them would go untested.
CASE_FIELDS = frozenset({"name", "program", "sections", "table", "residue", "tableText",
                         "tableLength", "sign", "unsign", "append", "edits", "ignoreCertificates",
                         "expect", "programLength", "read", "writtenSha256"})
EDIT_FIELDS = frozenset({"at", "offset", "xor"})

# The rules the launcher's reader names, as its SectionsError::rule gives them.
RULES = frozenset({"io", "write", "unknownProgram", "peHeaders", "elfHeaders",
                   "certificatesUnaligned", "certificatesNotAtEnd", "certificatesInsideImage",
                   "tableLength", "tableHash", "tableJson", "schema", "programLength",
                   "sectionName", "sectionDigestText", "sectionTooLarge", "sectionPlace",
                   "tableNotAfterSections", "sectionDigest", "missingSection", "noSections",
                   "cancelled"})

# The tiny PE's optional header, its section table after it, and its certificate table's data
# directory: index 4 of the data directories, which begin 112 bytes into its PE32+ optional header.
OPTIONAL = 0x58
SECTIONS = OPTIONAL + 240
CERTIFICATE_DIRECTORY = OPTIONAL + 112 + 4 * 8

# The certificate table fake_sign lays out: one entry, its length, revision 2.0 and the type of
# PKCS#7 signed data, holding 16 bytes of 0x30, the DER tag a signature begins with.
FAKE_CERTIFICATE = struct.pack("<IHH", 24, 0x0200, 0x0002) + b"\x30" * 16

# Where the tiny ELF program's header of the section names begins: the second of its section
# headers, which begin at 0x200.
NAMES_HEADER = 0x240

# What a section of the tests holds: a runtime zip's stand-in, and a window program's.
ZIP, WINDOW = b"zip", b"elf"

SIZE_LIMITED_WRITE = """
import json, resource, signal, sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import payload
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
resource.setrlimit(resource.RLIMIT_FSIZE,
                   (int(sys.argv[4]), resource.getrlimit(resource.RLIMIT_FSIZE)[1]))
try:
    payload.append_sections(Path(sys.argv[2]), Path(sys.argv[3]),
                            [(name, Path(path)) for name, path in json.loads(sys.argv[5])])
except OSError as error:
    print(json.dumps([type(error).__name__, error.errno]))
else:
    print(json.dumps(["written", None]))
"""


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def set_certificates(file: bytearray, offset: int, size: int) -> None:
    struct.pack_into("<II", file, CERTIFICATE_DIRECTORY, offset, size)


def fake_sign(file: bytearray) -> int:
    """Lays a signature out on the tiny PE `file` as an Authenticode signer does, with nothing
    signed, as the launcher tests' fake_sign does: zeros to a multiple of 8, then a certificate
    table that ends the file, the data directory set to it. Gives back where the table starts."""
    file += bytes(-len(file) % payload.CERT_ALIGNMENT)
    offset = len(file)
    file += FAKE_CERTIFICATE
    set_certificates(file, offset, len(FAKE_CERTIFICATE))
    return offset


def sectioned(program: bytes, sections: list[tuple[str, bytes]], residue: int = 0) -> bytes:
    """`program` followed by `sections`, their table at `residue` and its trailer."""
    file = bytearray(program)
    listed = []
    for name, data in sections:
        listed.append(payload.Section(name, len(file), len(data), sha256(data)))
        file += data
    return bytes(file + payload.section_table(len(program), listed, residue))


def zipped(name: str, data: bytes, compression: int = zipfile.ZIP_STORED) -> bytes:
    """A zip archive of one member, `name` holding `data`."""
    archive_bytes = io.BytesIO()
    with zipfile.ZipFile(archive_bytes, "w", compression=compression) as archive:
        archive.writestr(name, data)
    return archive_bytes.getvalue()


# Where a zip's local file header and its central directory row keep their flags, and the flag
# that says the name is UTF-8.
LOCAL_HEADER, LOCAL_FLAGS = b"PK\x03\x04", 6
CENTRAL_ROW, CENTRAL_FLAGS = b"PK\x01\x02", 8
UTF8_NAME = 0x800

# The size of a zip's local file header before its name, and where in it the name's and the extra
# field's lengths are.
LOCAL_HEADER_LEN, LOCAL_NAME_LENGTHS = 30, 26


def utf8_flagged(name: bytes) -> bytes:
    """A zip archive of one member whose name, written as the bytes `name`, the archive flags as
    UTF-8 in its local header and its central directory."""
    stand_in = "@" * len(name)
    data = bytearray(zipped(stand_in, b"{}").replace(stand_in.encode(), name))
    for header, flags in ((LOCAL_HEADER, LOCAL_FLAGS), (CENTRAL_ROW, CENTRAL_FLAGS)):
        at = data.find(header) + flags
        struct.pack_into("<H", data, at, struct.unpack_from("<H", data, at)[0] | UTF8_NAME)
    return bytes(data)


def deflate_damaged() -> bytes:
    """A zip archive whose deflated build-info.json begins with a block of the type deflate
    reserves, which no inflater reads."""
    data = bytearray(zipped(payload.BUILD_INFO, json.dumps({"version": "1.0.0"}).encode(),
                            zipfile.ZIP_DEFLATED))
    at = data.find(LOCAL_HEADER)
    name_length, extra_length = struct.unpack_from("<HH", data, at + LOCAL_NAME_LENGTHS)
    # The first block's header bits, least first: the last block, then type 3, reserved.
    data[at + LOCAL_HEADER_LEN + name_length + extra_length] = 0xFF
    return bytes(data)


def written(program: bytes, appended: bytes, table: object) -> bytes:
    """`program`, then `appended`, then the JSON of `table` closed by its trailer."""
    text = json.dumps(table, separators=(",", ":")).encode("utf-8")
    return program + appended + payload.table_and_trailer(text)


def table(program_length: object, sections: list[dict]) -> dict:
    return {"schema": 1, "programLength": program_length, "sections": sections}


def entry(name: str = payload.RUNTIME_SECTION, offset: object = ELF_END, size: object = 3,
          digest: str = sha256(ZIP)) -> dict:
    return {"name": name, "offset": offset, "size": size, "sha256": digest}


def build(case: dict) -> bytes:
    """The file a case's recipe builds: the program; each section's bytes; payload.py's table at the
    case's residue, or the case's own text closed by its trailer; then the signature, its removal,
    the bytes appended and the edits, each edit from where the build put what it names."""
    program = PROGRAMS[case["program"]]
    file = bytearray(program)
    anchors = {"start": 0, "programEnd": len(program)}
    listed = []
    for name, data in case["sections"]:
        data = bytes.fromhex(data)
        listed.append(payload.Section(name, len(file), len(data), sha256(data)))
        file += data
    anchors["table"] = len(file)
    if case.get("table") == "writer" and "tableText" not in case and "tableLength" not in case:
        file += payload.section_table(len(program), listed, case["residue"])
    elif "table" not in case and "residue" not in case:
        text = case["tableText"].encode("utf-8")
        length = case.get("tableLength", len(text))
        if length < len(text):
            raise AssertionError(f"{case['name']}: a table is padded, never cut")
        file += payload.table_and_trailer(text + payload.TABLE_PADDING * (length - len(text)))
    else:
        raise AssertionError(f"{case['name']}: a table is the writer's at a residue, or a text")
    anchors["trailer"] = len(file) - payload.TRAILER_LEN
    if case.get("sign"):
        anchors["certificates"] = fake_sign(file)
    if case.get("unsign"):
        del file[anchors["certificates"]:]
        set_certificates(file, 0, 0)
    file += bytes.fromhex(case.get("append", ""))
    anchors["end"] = len(file)
    for edit in case.get("edits", ()):
        mask = bytes.fromhex(edit["xor"])
        if len(mask) != 1:
            raise AssertionError(f"{case['name']}: an edit changes one byte")
        file[anchors[edit["at"]] + edit["offset"]] ^= mask[0]
    return bytes(file)


class Folder(unittest.TestCase):
    """A test with a temporary folder of its own to write files into."""

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory(prefix="gdl payload tests ")
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.count = 0

    def file(self, data: bytes, name: str | None = None) -> Path:
        self.count += 1
        path = self.folder / (name or f"file-{self.count}")
        path.write_bytes(data)
        return path

    def read(self, data: bytes) -> payload.LauncherFile:
        return payload.read_sections(self.file(data))

    def rule_of(self, data: bytes) -> str:
        try:
            self.read(data)
        except payload.SectionsError as error:
            return error.rule
        return "accepted"

    def refusal(self, call) -> payload.SectionsError:
        with self.assertRaises(payload.SectionsError) as caught:
            call()
        return caught.exception


class TableTests(Folder):
    def test_cases_follow_the_shared_section_vectors(self):
        self.assertEqual(VECTORS["schema"], 1)
        self.assertEqual(set(VECTORS["programs"]), {"pe", "elf"})
        self.assertEqual((len(PE), len(ELF)), (PE_END, ELF_END))
        names = set()
        for case in VECTORS["cases"]:
            name = case["name"]
            with self.subTest(case=name):
                self.assertNotIn(name, names)
                names.add(name)
                self.assertEqual(set(case) - CASE_FIELDS, set())
                for edit in case.get("edits", ()):
                    self.assertEqual(set(edit), EDIT_FIELDS)
                accepted = case["expect"] == "accepted"
                self.assertTrue(accepted or case["expect"] in RULES, case["expect"])
                self.assertEqual(("programLength" in case, "read" in case), (accepted, accepted))
                self.assertEqual("writtenSha256" in case, accepted and "table" in case)
                file = bytearray(build(case))
                if "writtenSha256" in case:
                    self.assertEqual(sha256(file), case["writtenSha256"])
                if case.get("ignoreCertificates"):
                    set_certificates(file, 0, 0)
                try:
                    found = self.read(bytes(file))
                except payload.SectionsError as error:
                    self.assertEqual(error.rule, case["expect"], error.detail)
                    continue
                self.assertEqual(case["expect"], "accepted")
                self.assertEqual(found.program_length, case["programLength"])
                self.assertEqual([[section.name, section.offset, section.size]
                                  for section in found.sections], case["read"])
                self.assertEqual(found.length, len(file))

    def test_the_writer_writes_what_the_fixtures_write(self):
        # A launcher file written at a residue of 0, unsigned and untouched, is the shipped writer's
        # own: written through files, it is the file the launcher's tests build.
        plain = [case for case in VECTORS["cases"]
                 if case.get("table") == "writer" and case["residue"] == 0
                 and not {"sign", "unsign", "append", "edits"} & set(case)]
        self.assertEqual({case["program"] for case in plain}, {"pe", "elf"})
        self.assertTrue(any(len(case["sections"]) > 1 for case in plain))
        self.assertTrue(any(not case["sections"] for case in plain))
        for case in plain:
            with self.subTest(case=case["name"]):
                program = self.file(PROGRAMS[case["program"]])
                sections = [(name, self.file(bytes.fromhex(data)))
                            for name, data in case["sections"]]
                output = self.folder / f"{case['name']}.out"
                written = payload.append_sections(program, output, sections)
                data = output.read_bytes()
                self.assertEqual(sha256(data), case["writtenSha256"])
                self.assertEqual(written.length, len(data))
                self.assertEqual(written.program_length, case["programLength"])
                self.assertIsNone(written.certificates)
                self.assertEqual([[section.name, section.offset, section.size]
                                  for section in written.sections], case["read"])
                self.assertEqual(payload.read_sections(output), written)

    def test_a_signed_overlaid_or_sectioned_program_is_refused(self):
        signed = bytearray(PE)
        fake_sign(signed)
        overlaid = PE + b"\xcc" * 100
        carrying = sectioned(ELF, [(payload.RUNTIME_SECTION, ZIP)])
        signed_carrying = bytearray(sectioned(PE, [(payload.RUNTIME_SECTION, ZIP)]))
        fake_sign(signed_carrying)
        zip_file = self.file(ZIP, "runtime.zip")
        for what, program, rule in (
                ("a signed PE", bytes(signed), "signed"),
                ("a PE with other data after it", overlaid, "overlay"),
                ("an ELF program and a byte", ELF + b"\0", "overlay"),
                ("a launcher file", carrying, "carriesSections"),
                ("a signed launcher file", bytes(signed_carrying), "signed"),
                ("text", b"not a program, though long enough to hold a header of 64" * 2,
                 "unknownProgram"),
                ("a PE whose section runs past it", PE[:-1], "peHeaders")):
            with self.subTest(what):
                output = self.folder / "launcher"
                error = self.refusal(lambda: payload.append_sections(
                    self.file(program), output, [(payload.RUNTIME_SECTION, zip_file)]))
                self.assertEqual(error.rule, rule, error.detail)
                self.assertFalse(output.exists())
        # The writer never takes the place of a file already there, nor leaves one it began.
        output = self.file(b"kept")
        with self.assertRaises(FileExistsError):
            payload.append_sections(self.file(ELF), output, [(payload.RUNTIME_SECTION, zip_file)])
        self.assertEqual(output.read_bytes(), b"kept")
        output = self.folder / "unfinished"
        with self.assertRaises(FileNotFoundError):
            payload.append_sections(self.file(ELF), output,
                                    [(payload.RUNTIME_SECTION, zip_file),
                                     (payload.WINDOW_SECTION, self.folder / "missing")])
        self.assertFalse(output.exists())

    @unittest.skipIf(os.name == "nt", "Windows keeps no permission bits but read-only")
    def test_the_written_file_takes_the_programs_mode(self):
        zip_file = self.file(ZIP)
        for mode in (payload.LAUNCHER_MODE, 0o700, 0o644):
            with self.subTest(mode=oct(mode)):
                program = self.file(ELF)
                os.chmod(program, mode)
                output = self.folder / f"launcher-{mode:o}"
                payload.append_sections(program, output, [(payload.RUNTIME_SECTION, zip_file)])
                self.assertEqual(stat.S_IMODE(os.stat(output).st_mode), mode)

    def test_a_file_whose_mode_cannot_be_copied_is_not_left_behind(self):
        output = self.folder / "launcher"
        with mock.patch.object(payload.shutil, "copymode",
                               side_effect=PermissionError("mode refused")) as copymode, \
                self.assertRaisesRegex(PermissionError, "mode refused"):
            payload.append_sections(self.file(ELF, "program"), output,
                                    [(payload.RUNTIME_SECTION, self.file(ZIP))])
        copymode.assert_called_once_with(self.folder / "program", output)
        self.assertFalse(output.exists())

    @unittest.skipIf(os.name == "nt", "Windows has no file size limit to run into")
    def test_a_write_the_file_size_limit_cuts_short_is_not_left_behind(self):
        program = self.file(ELF, "program")
        runtime = [(payload.RUNTIME_SECTION, str(self.file(ZIP)))]
        missing = [(payload.WINDOW_SECTION, str(self.folder / "missing"))]
        for sections, raised in ((runtime, ["OSError", errno.EFBIG]),
                                 (runtime + missing, ["FileNotFoundError", errno.ENOENT])):
            with self.subTest(raised=raised[0]):
                output = self.folder / f"launcher-{raised[0]}"
                result = subprocess.run(
                    [sys.executable, "-B", "-c", SIZE_LIMITED_WRITE,
                     str(ROOT / "scripts" / "release"), str(program), str(output),
                     str(len(ELF) // 2), json.dumps(sections)],
                    capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(result.stdout), raised, result.stderr)
                self.assertFalse(output.exists())

    def test_bad_section_names_are_refused_before_anything_is_written(self):
        zip_file = self.file(ZIP)
        for names in ([""], ["n" * (payload.MAX_SECTION_NAME + 1)], ["tab\tbetween"], ["\x7f"],
                      ["é"], [payload.RUNTIME_SECTION, payload.RUNTIME_SECTION]):
            with self.subTest(names=names):
                output = self.folder / "launcher"
                error = self.refusal(lambda: payload.append_sections(
                    self.file(ELF), output, [(name, zip_file) for name in names]))
                self.assertEqual(error.rule, "sectionName")
                self.assertFalse(output.exists())
        # The longest name, printable ASCII, and names that differ only in case are all a section's.
        names = ["n" * payload.MAX_SECTION_NAME, "a name of printable ASCII: ~!", "runtime.zip",
                 "Runtime.zip"]
        output = self.folder / "launcher"
        written = payload.append_sections(self.file(ELF), output,
                                          [(name, zip_file) for name in names])
        self.assertEqual([section.name for section in payload.read_sections(output).sections],
                         names)
        self.assertEqual(written.length, output.stat().st_size)

    def test_the_file_is_padded_to_a_multiple_of_8(self):
        for program in (PE, ELF):
            for sizes in [[size] for size in range(17)] + [[], [1, 2], [7, 9, 0]]:
                with self.subTest(program=len(program), sizes=sizes):
                    files = [(f"part{at}", self.file(bytes(range(size))))
                             for at, size in enumerate(sizes)]
                    output = self.folder / f"launcher-{self.count}"
                    written = payload.append_sections(self.file(program), output, files)
                    data = output.read_bytes()
                    self.assertEqual(len(data) % payload.CERT_ALIGNMENT, 0)
                    self.assertEqual(data[-len(payload.MAGIC):], payload.MAGIC)
                    self.assertEqual(payload.read_sections(output), written)
                    table_len = int.from_bytes(data[-payload.TRAILER_LEN:][:8], "little")
                    table = data[-payload.TRAILER_LEN - table_len:-payload.TRAILER_LEN]
                    unpadded = table.rstrip(payload.TABLE_PADDING)
                    self.assertLess(len(table) - len(unpadded), payload.CERT_ALIGNMENT)
                    self.assertEqual(unpadded, json.dumps(json.loads(unpadded), sort_keys=True,
                                                          separators=(",", ":")).encode())
        # Every residue the tests give the writer comes out as asked.
        for residue in range(payload.CERT_ALIGNMENT):
            self.assertEqual(len(sectioned(ELF, [("part", ZIP)], residue)) % 8, residue)
        with self.assertRaises(ValueError):
            payload.section_table(ELF_END, [], payload.CERT_ALIGNMENT)

    def test_the_runtime_record_is_read(self):
        record = {"version": "1.0.0-beta", "platform": "linux-x64", "executable": "gauntlet",
                  "files": {"VERSION": sha256(b"1.0.0-beta\n")}}
        runtime = io.BytesIO()
        with zipfile.ZipFile(runtime, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("VERSION", "1.0.0-beta\n")
            archive.writestr(payload.BUILD_INFO, json.dumps(record, indent=2) + "\n")
        launcher = self.file(sectioned(ELF, [(payload.RUNTIME_SECTION, runtime.getvalue()),
                                             (payload.WINDOW_SECTION, WINDOW)]))
        self.assertEqual(payload.runtime_build_info(launcher), record)
        for what, sections, rule in (
                ("no runtime", [(payload.WINDOW_SECTION, WINDOW)], "missingSection"),
                ("a runtime named in another case", [("Runtime.zip", runtime.getvalue())],
                 "missingSection"),
                ("a runtime that is no zip", [(payload.RUNTIME_SECTION, b"not a zip")], "archive"),
                ("a runtime without its record",
                 [(payload.RUNTIME_SECTION, zipped("VERSION", b"1"))], "incomplete"),
                ("a record that is not JSON",
                 [(payload.RUNTIME_SECTION, zipped(payload.BUILD_INFO, b"{"))], "buildInfo"),
                ("a record that is no object",
                 [(payload.RUNTIME_SECTION, zipped(payload.BUILD_INFO, b"[]"))], "buildInfo")):
            with self.subTest(what):
                path = self.file(sectioned(ELF, sections))
                self.assertEqual(self.refusal(lambda: payload.runtime_build_info(path)).rule, rule)
        # The runtime's sections are checked before its record is read.
        tampered = bytearray(launcher.read_bytes())
        tampered[ELF_END + 10] ^= 1
        path = self.file(bytes(tampered))
        self.assertEqual(self.refusal(lambda: payload.runtime_build_info(path)).rule,
                         "sectionDigest")

    def test_a_runtime_python_cannot_read_is_refused_by_a_rule(self):
        # What Python's zip and JSON readers raise past their usual errors is a refusal too,
        # named as the launcher names it, and the command line's one error line.
        too_deep = payload.MAX_JSON_DEPTH + 1
        nested = b'{"a":' * too_deep + b"1" + b"}" * too_deep
        deep = b"[" * 5000 + b"]" * 5000
        for what, runtime, rule in (
                ("a record nested deeper than the launcher reads",
                 zipped(payload.BUILD_INFO, nested), "buildInfo"),
                ("a record nested deeper than Python's parser goes",
                 zipped(payload.BUILD_INFO, deep), "buildInfo"),
                ("a record holding a constant that is not JSON",
                 zipped(payload.BUILD_INFO, b'{"weight": NaN}'), "buildInfo"),
                ("a record with a lone surrogate",
                 zipped(payload.BUILD_INFO, b'{"name": "\\ud800"}'), "buildInfo"),
                ("a name flagged as UTF-8 that is not", utf8_flagged(b"\xff" * 4), "archive"),
                ("a record whose compressed bytes are damaged", deflate_damaged(), "damaged")):
            with self.subTest(what):
                path = self.file(sectioned(ELF, [(payload.RUNTIME_SECTION, runtime)]))
                self.assertEqual(self.refusal(lambda: payload.runtime_build_info(path)).rule, rule)
                refused = io.StringIO()
                with contextlib.redirect_stderr(refused), \
                        contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(payload.main(["read", str(path)]), 1)
                self.assertRegex(refused.getvalue(), rf"\Aerror: {rule}: [^\n]+\n\Z")

    def test_numbers_that_are_not_unsigned_64_bit_integers_are_refused(self):
        self.assertEqual(self.rule_of(written(ELF, ZIP, table(ELF_END, [entry()]))), "accepted")
        for value in (1.0, True, -1, 2 ** 64, "1", None):
            for key in ("schema", "programLength"):
                with self.subTest(key=key, value=value):
                    listed = table(ELF_END, [entry()])
                    listed[key] = value
                    self.assertEqual(self.rule_of(written(ELF, ZIP, listed)), "tableJson")
            for key in ("offset", "size"):
                with self.subTest(key=key, value=value):
                    self.assertEqual(self.rule_of(written(ELF, ZIP, table(
                        ELF_END, [dict(entry(), **{key: value})]))), "tableJson")
        # The largest unsigned 64-bit integer is one, and only the program's length is wrong.
        largest = table(payload.U64_MAX, [entry()])
        self.assertEqual(self.rule_of(written(ELF, ZIP, largest)), "programLength")
        # The constants Python's JSON takes are not JSON.
        for constant in ("NaN", "Infinity", "-Infinity"):
            text = json.dumps(table(ELF_END, [entry()]), separators=(",", ":"))
            text = text.replace('"schema":1', f'"schema":1,"weight":{constant}')
            with self.subTest(constant=constant):
                self.assertEqual(self.rule_of(ELF + ZIP + payload.table_and_trailer(text.encode())),
                                 "tableJson")

    def test_the_command_line_appends_and_reads(self):
        record = {"version": "1.0.1", "platform": "windows-x64", "executable": "gauntlet.exe",
                  "files": {}}
        runtime = io.BytesIO()
        with zipfile.ZipFile(runtime, "w") as archive:
            archive.writestr(payload.BUILD_INFO, json.dumps(record))
        program, zip_file = self.file(PE), self.file(runtime.getvalue())
        output = self.folder / "GauntletDarkLegacy-1.0.1-windows-x64-launcher.exe"
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            self.assertEqual(payload.main(["append", str(program), str(output),
                                           "--section", f"runtime.zip={zip_file}"]), 0)
        size = len(runtime.getvalue())
        digest = sha256(runtime.getvalue())
        self.assertEqual(printed.getvalue().splitlines(),
                         [f"length: {output.stat().st_size}",
                          f"section: runtime.zip {PE_END} {size} {digest}"])
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            self.assertEqual(payload.main(["read", str(output)]), 0)
        self.assertEqual(printed.getvalue().splitlines(),
                         [f"programLength: {PE_END}",
                          f"section: runtime.zip {PE_END} {size} {digest}", "version: 1.0.1",
                          "platform: windows-x64", "executable: gauntlet.exe"])
        # A refusal names its rule, and the program is no launcher file.
        refused = io.StringIO()
        with contextlib.redirect_stderr(refused):
            self.assertEqual(payload.main(["read", str(program)]), 1)
        self.assertEqual(refused.getvalue(), "error: noSections: the file carries no sections\n")
        refused = io.StringIO()
        with contextlib.redirect_stderr(refused):
            self.assertEqual(payload.main(["append", str(output), str(self.folder / "again"),
                                           "--section", f"runtime.zip={zip_file}"]), 1)
        self.assertEqual(refused.getvalue(),
                         "error: carriesSections: the program already carries sections\n")


class LayoutTests(Folder):
    """Where a program ends by its headers, as the launcher's reader finds it."""

    def layout(self, program: bytes):
        return payload.program_layout(io.BytesIO(program), len(program))

    def end_of(self, program: bytes) -> int:
        return self.layout(program)[0]

    def refused(self, program: bytes) -> tuple[str, str]:
        error = self.refusal(lambda: self.layout(program))
        return error.rule, error.detail

    @staticmethod
    def changed(program: bytes, *fields: tuple[str, int, int]) -> bytes:
        """`program` with each little-endian field of the struct format given set to a value."""
        data = bytearray(program)
        for form, at, value in fields:
            struct.pack_into("<" + form, data, at, value)
        return bytes(data)

    def test_tiny_programs_end_where_their_headers_say(self):
        self.assertEqual(self.layout(PE), (PE_END, None))
        signed = bytearray(PE)
        offset = fake_sign(signed)
        self.assertEqual(self.layout(bytes(signed)), (PE_END, (offset, len(FAKE_CERTIFICATE))))
        self.assertEqual(self.layout(ELF), (ELF_END, None))
        self.assertEqual(self.end_of(ELF + b"\xcc" * 0x400), ELF_END)

    def test_a_pe_ends_at_its_furthest_section_or_its_headers(self):
        two = self.changed(PE, ("H", 0x46, 2), ("I", SECTIONS + 40 + 16, 0x200),
                           ("I", SECTIONS + 40 + 20, 0x400)) + bytes(0x200)
        self.assertEqual(self.end_of(two), 0x600)
        empty = self.changed(two, ("I", SECTIONS + 40 + 16, 0), ("I", SECTIONS + 40 + 20, 0x100000))
        self.assertEqual(self.end_of(empty), PE_END)
        headers = self.changed(PE, ("I", OPTIONAL + 60, 0x500)) + bytes(0x100)
        self.assertEqual(self.end_of(headers), 0x500)
        # An optional header that ends with its count of data directories holds no certificate
        # table's directory, nor one that holds that directory's offset and not its size.
        shortest = bytearray(self.changed(PE, ("H", 0x54, 112)))
        shortest[OPTIONAL + 112:OPTIONAL + 152] = PE[SECTIONS:SECTIONS + 40]
        self.assertEqual(self.layout(bytes(shortest)), (PE_END, None))
        partial = bytearray(self.changed(PE, ("H", 0x54, 148), ("I", OPTIONAL + 144, 0x400)))
        partial[OPTIONAL + 148:OPTIONAL + 188] = PE[SECTIONS:SECTIONS + 40]
        self.assertEqual(self.layout(bytes(partial)), (PE_END, None))

    def test_a_pe32_keeps_its_directories_where_pe32_does(self):
        pe32 = self.changed(PE, ("H", OPTIONAL, 0x10B), ("I", OPTIONAL + 108, 0))
        self.assertEqual(self.layout(pe32), (PE_END, None))
        pe32 = self.changed(pe32, ("I", OPTIONAL + 92, 16), ("I", OPTIONAL + 96 + 32, PE_END),
                            ("I", OPTIONAL + 96 + 36, 24)) + b"\x30" * 24
        self.assertEqual(self.layout(pe32), (PE_END, (PE_END, 24)))
        self.assertEqual(self.layout(self.changed(pe32, ("I", OPTIONAL + 92, 4))), (PE_END, None))

    def test_the_coff_string_table_takes_at_least_its_length_field(self):
        for field, length in ((0, 4), (3, 4), (4, 4), (9, 9)):
            with self.subTest(field=field):
                pe = self.changed(PE, ("I", 0x4C, PE_END), ("I", 0x50, 1))
                pe += bytes(18) + struct.pack("<I", field) + bytes(length - 4)
                self.assertEqual(self.end_of(pe), len(pe))
        within = self.changed(PE, ("I", 0x4C, 0x300), ("I", 0x50, 3))
        self.assertEqual(self.end_of(within), PE_END)
        reaching = self.changed(PE, ("I", 0x4C, 0x3F0), ("I", 0x50, 9))
        reaching += bytes(0x3F0 + 9 * 18 + 4 - len(reaching))
        self.assertEqual(self.end_of(reaching), len(reaching))

    def test_pe_headers_that_do_not_say_where_it_ends_are_refused(self):
        past = "PE headers run past the file"
        symbols = self.changed(PE, ("I", 0x4C, PE_END), ("I", 0x50, 1))
        for what, pe, detail in (
                ("sections past the file", self.changed(PE, ("H", 0x46, 0xFFFF)), past),
                ("an optional header too long", self.changed(PE, ("H", 0x54, 4097)), past),
                ("another magic", self.changed(PE, ("H", OPTIONAL, 0x10C)),
                 "unknown optional header magic"),
                ("no optional header", self.changed(PE, ("H", 0x54, 0)),
                 "unknown optional header magic"),
                ("an optional header without its count of data directories",
                 self.changed(PE, ("H", 0x54, 111)), "optional header too short"),
                ("a section's data past the file", self.changed(PE, ("I", SECTIONS + 16, 0x201)),
                 "PE sections run past the file"),
                ("headers longer than the file", self.changed(PE, ("I", OPTIONAL + 60, 0x401)),
                 "PE sections run past the file"),
                ("symbols past the file", symbols + bytes(18 + 3),
                 "the COFF symbol table runs past the file"),
                ("a string table past the file", symbols + bytes(18) + struct.pack("<I", 9)
                 + bytes(4), "the COFF string table runs past the file")):
            with self.subTest(what):
                self.assertEqual(self.refused(pe), ("peHeaders", detail))

    def test_what_is_neither_a_pe_nor_an_x86_64_elf_is_unknown(self):
        for what, program in (
                ("nothing", b""),
                ("a PE cut short of its DOS header", PE[:63]),
                ("an ELF program cut short of its header", ELF[:63]),
                ("text", b"not a program, though long enough to hold a header of 64" * 2),
                ("a PE signature past the file", self.changed(PE, ("I", 0x3C, PE_END - 23))),
                ("no PE signature", self.changed(PE, ("B", 0x43, 1))),
                ("a 32-bit ELF program", self.changed(ELF, ("B", 4, 1))),
                ("a big-endian ELF program", self.changed(ELF, ("B", 5, 2))),
                ("an ELF program for another machine", self.changed(ELF, ("H", 18, 183))),
                ("no ELF magic", self.changed(ELF, ("B", 3, ord("G"))))):
            with self.subTest(what):
                self.assertEqual(self.refused(program)[0], "unknownProgram")
        last = self.changed(PE, ("I", 0x3C, PE_END - 24))
        self.assertEqual(self.refused(last)[0], "unknownProgram")
        self.assertEqual(self.refused(last[:PE_END - 24] + b"PE\0\0" + last[PE_END - 20:])[0],
                         "peHeaders")

    def test_an_elf_program_ends_at_its_furthest_range(self):
        names_at = struct.unpack_from("<Q", ELF, NAMES_HEADER + 24)[0]
        names = self.changed(ELF + bytes(0x10), ("Q", NAMES_HEADER + 32, 0x290 - names_at))
        self.assertEqual(self.end_of(names), 0x290)
        nobits = self.changed(names, ("I", NAMES_HEADER + 4, 8), ("Q", NAMES_HEADER + 32, 1 << 40))
        self.assertEqual(self.end_of(nobits), ELF_END)
        segment = self.changed(ELF + bytes(0x10), ("Q", 64 + 32, 0x290))
        self.assertEqual(self.end_of(segment), 0x290)
        programs = bytearray(ELF + bytes(0x80))
        programs[0x300 - 56:0x300] = ELF[64:120]
        self.assertEqual(self.end_of(self.changed(bytes(programs), ("Q", 32, 0x300 - 56))), 0x300)
        bare = self.changed(ELF, ("Q", 32, 0), ("Q", 40, 0), ("H", 54, 0), ("H", 56, 0),
                            ("H", 58, 0), ("H", 60, 0))
        self.assertEqual(self.end_of(bare), 64)

    def test_elf_headers_that_do_not_say_where_it_ends_are_refused(self):
        ranges = "ELF ranges run past the file"
        entries = "the ELF header entries are not of ELF64's lengths"
        for what, elf, detail in (
                ("a count of program headers kept elsewhere", self.changed(ELF, ("H", 56, 0xFFFF)),
                 "the number of ELF program headers lies in the first section header"),
                ("a count of section headers kept elsewhere", self.changed(ELF, ("H", 60, 0)),
                 "the number of ELF section headers lies in the first section header"),
                ("program headers of 64 bytes", self.changed(ELF, ("H", 54, 64)), entries),
                ("section headers of 40 bytes", self.changed(ELF, ("H", 58, 40)), entries),
                ("section headers past the file", self.changed(ELF, ("Q", 40, 0x201)), ranges),
                ("program headers past 2^64", self.changed(ELF, ("Q", 32, payload.U64_MAX - 8)),
                 ranges),
                ("a segment past the file", self.changed(ELF, ("Q", 64 + 32, 0x281)), ranges),
                ("a segment past 2^64", self.changed(ELF, ("Q", 64 + 8, payload.U64_MAX)), ranges),
                ("section names past the file", self.changed(ELF, ("Q", NAMES_HEADER + 32, 0x100)),
                 ranges),
                ("section names past 2^64",
                 self.changed(ELF, ("Q", NAMES_HEADER + 24, payload.U64_MAX)), ranges),
                ("program headers, none of them, past the file",
                 self.changed(ELF, ("H", 56, 0), ("Q", 32, 0x281)), ranges)):
            with self.subTest(what):
                self.assertEqual(self.refused(elf), ("elfHeaders", detail))


class VersionTests(unittest.TestCase):
    def test_valid_and_invalid_versions(self):
        for version in VALID_VERSIONS:
            with self.subTest(version=version):
                self.assertIsNotNone(payload.SEMVER.fullmatch(version))
                self.assertIsNotNone(payload.version_order(version))
                self.assertEqual(payload.version_order("v" + version),
                                 payload.version_order(version))
        for version in INVALID_VERSIONS:
            with self.subTest(version=version):
                self.assertIsNone(payload.SEMVER.fullmatch(version))
                if not version.startswith("v"):
                    self.assertIsNone(payload.version_order(version))
        for tag in SEMVER_VECTORS["tag"]["invalid"]:
            with self.subTest(tag=tag):
                self.assertIsNone(payload.version_order(tag))
        self.assertIsNone(payload.version_order(None))
        self.assertIsNone(payload.version_order("vv1.2.3"))

    def test_semver_precedence_including_numeric_identifiers_and_stable(self):
        for chain in SEMVER_VECTORS["ascending"]:
            for older, newer in zip(chain, chain[1:]):
                with self.subTest(older=older, newer=newer):
                    self.assertLess(payload.version_order(older), payload.version_order(newer))

    def test_build_metadata_is_not_an_upgrade_or_a_prerelease_label(self):
        for first, second in SEMVER_VECTORS["equal"]:
            with self.subTest(first=first, second=second):
                self.assertIsNotNone(payload.version_order(first))
                self.assertEqual(payload.version_order(first), payload.version_order(second))
        for tag in SEMVER_VECTORS["prerelease"]["yes"]:
            with self.subTest(tag=tag):
                self.assertTrue(payload.is_prerelease(tag))
        for tag in SEMVER_VECTORS["prerelease"]["no"]:
            with self.subTest(tag=tag):
                self.assertFalse(payload.is_prerelease(tag))
        with self.assertRaises(ValueError):
            payload.is_prerelease("main")

    def test_alpha_line_sorts_around_the_new_line(self):
        first_beta = payload.version_order(FIRST_BETA)
        for tag in SEMVER_VECTORS["betaBoundary"]["below"]:
            with self.subTest(tag=tag):
                self.assertLess(payload.version_order(tag), first_beta)
        for tag in SEMVER_VECTORS["betaBoundary"]["above"]:
            with self.subTest(tag=tag):
                self.assertGreater(payload.version_order(tag), first_beta)

    @unittest.skipUnless(shutil.which("cmake"), "CMake is not installed")
    def test_cmake_and_python_accept_the_same_version_grammar(self):
        with tempfile.TemporaryDirectory(prefix="gdl version ") as directory:
            path = Path(directory) / "version.cmake"
            path.write_text(
                'cmake_minimum_required(VERSION 3.20)\n'
                f'include("{(ROOT / "cmake/GdlVersion.cmake").as_posix()}")\n'
                'file(READ "${CMAKE_CURRENT_LIST_DIR}/VERSION-input" TEST_VERSION)\n'
                'gdl_version_core("${TEST_VERSION}" core)\nmessage(STATUS "Core=${core}")\n',
                encoding="utf-8")
            for version in (*VALID_VERSIONS, *INVALID_VERSIONS):
                with self.subTest(version=version):
                    (path.parent / "VERSION-input").write_text(version, encoding="utf-8")
                    result = subprocess.run(["cmake", "-P", str(path)],
                                            capture_output=True, text=True, timeout=15)
                    self.assertEqual(result.returncode == 0, version in VALID_VERSIONS,
                                     result.stdout + result.stderr)
                    if version in VALID_VERSIONS:
                        core = version.split("+", 1)[0].split("-", 1)[0]
                        self.assertIn("Core=" + core, result.stdout)


def on_system(name: str) -> contextlib.AbstractContextManager[object]:
    return mock.patch.object(payload, "os", SimpleNamespace(name=name))


class RetryTests(Folder):
    def test_windows_transient_file_lock_is_retried(self):
        operation = mock.Mock(side_effect=[PermissionError("scanner"), 42])
        with on_system("nt"), mock.patch("payload.time.sleep") as sleep:
            self.assertEqual(payload.retry_locked(operation), 42)
        self.assertEqual(operation.call_count, 2)
        sleep.assert_called_once_with(0.2)

    def test_windows_file_lock_retry_is_bounded(self):
        operation = mock.Mock(side_effect=PermissionError("permanent"))
        with on_system("nt"), mock.patch("payload.time.monotonic", side_effect=[0, 9]):
            with self.assertRaises(PermissionError):
                payload.retry_locked(operation)
        operation.assert_called_once()

    def test_a_permission_error_off_windows_fails_at_once(self):
        operation = mock.Mock(side_effect=PermissionError("denied"))
        with on_system("posix"), mock.patch("payload.time.sleep") as sleep:
            with self.assertRaises(PermissionError):
                payload.retry_locked(operation)
        operation.assert_called_once()
        sleep.assert_not_called()

    def test_a_locked_clean_up_of_a_temporary_directory_is_retried(self):
        attempts = []

        class Locked(tempfile.TemporaryDirectory):
            def cleanup(self) -> None:
                attempts.append(self.name)
                if len(attempts) == 1:
                    raise PermissionError("scanner")
                super().cleanup()

        with on_system("nt"), mock.patch("payload.time.sleep") as sleep, \
                mock.patch("payload.tempfile.TemporaryDirectory", Locked):
            with payload.temporary_directory(self.folder, "locked-") as folder:
                (folder / "held").write_bytes(b"held")
                self.assertEqual(folder.parent, self.folder)
                self.assertTrue(folder.name.startswith("locked-"))
        self.assertEqual(attempts, [str(folder)] * 2)
        self.assertFalse(folder.exists())
        sleep.assert_called_once_with(0.2)


class AssetNameTests(Folder):
    def names(self, version: str) -> list[str]:
        return [*(name for platform in PLATFORMS
                  for name in (payload.launcher_asset(version, platform),
                               payload.checksums_asset(version, platform),
                               payload.signature_asset(version, platform),
                               payload.licences_asset(version, platform))),
                payload.linux_member(version)]

    def test_the_new_line_names_its_assets_as_the_launcher_does(self):
        for version, expected in NEW_LINE_NAMES.items():
            with self.subTest(version=version):
                self.assertEqual(self.names(version), list(expected))
        with self.assertRaises(KeyError):
            payload.launcher_asset(FIRST_BETA, "macos-arm64")

    def test_no_new_line_name_is_an_alpha_release_name(self):
        for tag in ALPHA_TAGS:
            version = tag.removeprefix("v")
            for name in self.names(version):
                with self.subTest(name=name):
                    self.assertTrue(name.startswith(f"GauntletDarkLegacy-{version}-"))
                    self.assertFalse(name.endswith(ALPHA_SUFFIXES))

    def test_the_linux_asset_holds_the_launcher_alone(self):
        data = ELF + b"runtime"
        launcher = self.file(data)
        output = self.folder / payload.launcher_asset(FIRST_BETA, "linux-x64")
        self.assertEqual(payload.linux_asset(launcher, FIRST_BETA, output), output)
        with tarfile.open(output, "r:gz") as archive:
            members = archive.getmembers()
            self.assertEqual([(member.name, member.isreg(), member.mode, member.size)
                              for member in members],
                             [(payload.linux_member(FIRST_BETA), True, 0o755, len(data))])
            self.assertEqual(archive.extractfile(members[0]).read(), data)
        written = output.read_bytes()
        with self.assertRaises(FileExistsError):
            payload.linux_asset(launcher, FIRST_BETA, output)
        self.assertEqual(output.read_bytes(), written)


if __name__ == "__main__":
    unittest.main()
