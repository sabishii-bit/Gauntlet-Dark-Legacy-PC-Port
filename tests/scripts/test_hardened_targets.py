import pathlib
import re
import tempfile
import unittest
from typing import Optional
from unittest import mock

from test_hardened_sources import HARDENED_FOLDERS, OUTSIDE_HEADERS

ROOT = pathlib.Path(__file__).resolve().parents[2]

BASE_LIBRARY = "gdl::engine_base"
CHECKED_LIBRARY = '#include "engine/io/checked/CheckedLibrary.h"'
HARDENING_MODULE = "cmake/GdlHardening.cmake"
CHECKED_MODE = {"_MSVC_STL_HARDENING=1", "_GLIBCXX_ASSERTIONS",
                "_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST"}
CHECKED_MODE_MACRO = re.compile(
    r"_MSVC_STL_HARDENING\w*|_ITERATOR_DEBUG_LEVEL|_GLIBCXX_ASSERTIONS|_LIBCPP_HARDENING_MODE\w*")
STOP_MACRO = re.compile(r"_MSVC_STL_(?:USE_ABORT_AS_)?DOOM_FUNCTION")
BUILD_FOLDERS = ("cmake", "src", "tests", "tools")
FOLDER_SETUP = {"CMakeLists.txt", ".clang-tidy"}
COMMAND = re.compile(r"\b(\w+)\s*\(")
TARGET_COMMANDS = {"add_library", "target_link_libraries", "gdl_apply_compiler_options",
                   "gdl_harden_target", "set_target_properties"}


def build_files(root: pathlib.Path) -> dict[str, str]:
    paths = [root / "CMakeLists.txt", root / "CMakePresets.json"]
    for folder in BUILD_FOLDERS:
        paths += [path for path in (root / folder).rglob("*")
                  if path.name == "CMakeLists.txt" or path.suffix == ".cmake"]
    return {path.relative_to(root).as_posix(): re.sub(r"#[^\n]*", "",
                                                      path.read_text(encoding="utf-8"))
            for path in sorted(paths) if path.is_file()}


def words_of(text: str, command: str, target: str) -> list[str]:
    calls = re.findall(rf"\b{command}\(\s*{target}\b([^)]*)\)", text)
    return " ".join(calls).split()


def folder_findings(root: pathlib.Path, folder: str, target: str) -> list[str]:
    directory = root / folder
    if not (directory / "CMakeLists.txt").is_file():
        return [f"{folder} builds nothing"]
    findings = [f"{folder}/{path.name} is a folder" for path in sorted(directory.iterdir())
                if path.is_dir()]
    held = {path.name for path in directory.iterdir() if path.is_file()} - FOLDER_SETUP
    text = build_files(root)[f"{folder}/CMakeLists.txt"]
    listed = set(words_of(text, "add_library", target)) - {"STATIC"}
    if not any(name.endswith(".cpp") for name in listed):
        findings.append(f"{target} has no source")
    findings += [f"{folder}/{name} is not built" for name in sorted(held - listed)]
    findings += [f"{folder}/{name} is not there" for name in sorted(listed - held)]
    findings += [f"{folder}/{name} is no .h or .cpp file" for name in sorted(listed)
                 if not name.endswith((".h", ".cpp"))]
    if not re.search(rf"\bgdl_apply_compiler_options\({target}\).*\bgdl_harden_target\({target}\)",
                     text, re.DOTALL):
        findings.append(f"{target} is not hardened after its options")
    if not any(name.endswith(".cpp") and re.search(
            rf"^{re.escape(CHECKED_LIBRARY)}", (directory / name).read_text(encoding="utf-8"),
            re.MULTILINE) for name in listed & held):
        findings.append(f"{target} does not refuse an unchecked library")
    return findings


def second_build_findings(root: pathlib.Path, folder: str) -> list[str]:
    sources = sorted(path.name for path in (root / folder).glob("*.cpp"))
    findings = []
    for name, text in build_files(root).items():
        expected = 1 if name == f"{folder}/CMakeLists.txt" else 0
        findings += [f"{name} builds {folder}/{source} a second time" for source in sources
                     if len(re.findall(rf"(?<![\w.-]){re.escape(source)}(?![\w.-])",
                                       text)) > expected]
    return findings


def link_findings(root: pathlib.Path) -> list[str]:
    everything = "\n".join(build_files(root).values())
    findings = []
    for folder, target in HARDENED_FOLDERS.items():
        allowed = {"PUBLIC", "PRIVATE", "INTERFACE", *HARDENED_FOLDERS.values(),
                   *(f"gdl::{name}" for name in HARDENED_FOLDERS.values())}
        if any(holder.rpartition("/")[0] == folder for holder, _ in OUTSIDE_HEADERS.values()):
            allowed.add(BASE_LIBRARY)
        findings += [f"{target} links {name}" for name in
                     words_of(everything, "target_link_libraries", target) if name not in allowed]
    return findings


def command_findings(root: pathlib.Path) -> list[str]:
    findings = []
    for name, text in build_files(root).items():
        pieces = COMMAND.split(text)
        for command, words in zip(pieces[1::2], pieces[2::2]):
            if command.lower() == "link_libraries":
                findings.append(f"{name} calls link_libraries")
            findings += [f"{name} names {target} in {command}"
                         for target in HARDENED_FOLDERS.values() if command not in TARGET_COMMANDS
                         and re.search(rf"(?<!gdl::)(?<![\w.-]){target}(?![\w.-])", words)]
    return findings


def macro_findings(root: pathlib.Path) -> list[str]:
    findings = []
    for name, text in build_files(root).items():
        found = set(STOP_MACRO.findall(text))
        if name != HARDENING_MODULE:
            found |= set(CHECKED_MODE_MACRO.findall(text))
        findings += [f"{name} names {macro}" for macro in sorted(found)]
    return findings


def checked_mode_findings(root: pathlib.Path) -> list[str]:
    files = build_files(root)
    defined = set(files.get(HARDENING_MODULE, "").replace(")", " ").split())
    findings = [f"{HARDENING_MODULE} does not define {name}"
                for name in sorted(CHECKED_MODE - defined)]
    if not re.search(r'\boption\(GDL_HARDEN_ALL\s+"[^"]*"\s+OFF\)',
                     files.get("CMakeLists.txt", "")):
        findings.append("GDL_HARDEN_ALL is not off by default")
    return findings


def build_findings(root: pathlib.Path) -> list[str]:
    findings = []
    for folder, target in HARDENED_FOLDERS.items():
        findings += folder_findings(root, folder, target) + second_build_findings(root, folder)
    return (findings + link_findings(root) + command_findings(root) + macro_findings(root)
            + checked_mode_findings(root))


FOLDER = "src/engine/io/checked"
TARGET = HARDENED_FOLDERS[FOLDER]
READER_FOLDER = "src/engine/addons/package"
READER_TARGET = HARDENED_FOLDERS[READER_FOLDER]


def sound_folder(folder: str, target: str, library: str, name: str) -> dict[str, str]:
    return {
        f"{folder}/CMakeLists.txt": (f"add_library({target} STATIC\n    {name}.h\n    {name}.cpp)\n"
                                     f"add_library(gdl::{target} ALIAS {target})\n"
                                     f"target_link_libraries({target} PUBLIC {library})\n"
                                     f"gdl_apply_compiler_options({target})\n"
                                     f"gdl_harden_target({target})\n"),
        f"{folder}/.clang-tidy": "---\n",
        f"{folder}/{name}.h": "#pragma once\n",
        f"{folder}/{name}.cpp": f"{CHECKED_LIBRARY} // IWYU pragma: keep\n",
    }


TREE = {
    "CMakeLists.txt": 'option(GDL_HARDEN_ALL "Build every target checked" OFF)\n',
    HARDENING_MODULE: ("function(gdl_harden_target target)\n"
                       "    target_compile_definitions(${target} PRIVATE _MSVC_STL_HARDENING=1)\n"
                       "    target_compile_definitions(${target} PRIVATE\n"
                       "        _GLIBCXX_ASSERTIONS\n"
                       "        _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)\n"
                       "endfunction()\n"),
    "src/engine/CMakeLists.txt": "add_subdirectory(io/checked)\n",
    "tests/AddonTests.cmake": "set(GDL_ADDON_READER_TESTS ViewTests.cpp)\n",
    **sound_folder(FOLDER, TARGET, BASE_LIBRARY, "View"),
}


class HardenedTargetTests(unittest.TestCase):
    def findings_with(self, changes: dict[str, str],
                      second: Optional[dict[str, str]] = None) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            for name, text in {**TREE, **changes}.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text, encoding="utf-8")
            with mock.patch.dict(HARDENED_FOLDERS, {FOLDER: TARGET, **(second or {})}, clear=True):
                return build_findings(root)

    def findings_after(self, name: str, before: str, after: str) -> list[str]:
        self.assertIn(before, TREE[name])
        return self.findings_with({name: TREE[name].replace(before, after)})

    def test_the_hardened_targets_keep_every_rule(self):
        self.assertEqual(build_findings(ROOT), [])

    def test_a_sound_tree_passes(self):
        self.assertEqual(self.findings_with({}), [])
        self.assertEqual(self.findings_with({"tests/Notes.cmake": "# _ITERATOR_DEBUG_LEVEL\n"}), [])

    def test_a_missing_folder_does_not_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertIn(f"{FOLDER} builds nothing", build_findings(pathlib.Path(directory)))

    def test_every_file_of_the_folder_is_built(self):
        lists = f"{FOLDER}/CMakeLists.txt"
        for name in ("Loose.cpp", "Loose.h", "Loose.inl"):
            with self.subTest(name=name):
                self.assertEqual(self.findings_with({f"{FOLDER}/{name}": ""}),
                                 [f"{FOLDER}/{name} is not built"])
        self.assertEqual(self.findings_with({f"{FOLDER}/deeper/View.cpp": ""}),
                         [f"{FOLDER}/deeper is a folder"])
        self.assertEqual(self.findings_after(lists, "View.h\n", "View.h\n    Gone.cpp\n"),
                         [f"{FOLDER}/Gone.cpp is not there"])
        self.assertEqual(self.findings_with({
            lists: TREE[lists].replace("View.h\n", "View.h\n    Loose.cc\n"),
            f"{FOLDER}/Loose.cc": ""}), [f"{FOLDER}/Loose.cc is no .h or .cpp file"])
        self.assertIn(f"{TARGET} has no source",
                      self.findings_after(lists, "    View.cpp", "    "))

    def test_a_source_is_built_by_no_other_target(self):
        for name, path in (("src/engine/CMakeLists.txt", "io/checked/View.cpp"),
                           ("src/engine/CMakeLists.txt", '"${CHECKED_FOLDER}/View.cpp"'),
                           ("tests/AddonTests.cmake", f"${{CMAKE_SOURCE_DIR}}/{FOLDER}/View.cpp"),
                           (f"{FOLDER}/CMakeLists.txt", "View.cpp")):
            with self.subTest(name=name, path=path):
                self.assertEqual(
                    self.findings_with({name: f"{TREE[name]}add_library(loose STATIC {path})\n"}),
                    [f"{name} builds {FOLDER}/View.cpp a second time"])
        for path in ("OtherView.cpp", "io/Other-View.cpp", "View.cpp.in"):
            with self.subTest(path=path):
                self.assertEqual(self.findings_with({
                    "tests/AddonTests.cmake": f"add_library(other STATIC {path})\n"}), [])

    def test_a_target_is_hardened_after_its_options(self):
        lists = f"{FOLDER}/CMakeLists.txt"
        options = f"gdl_apply_compiler_options({TARGET})\n"
        hardening = f"gdl_harden_target({TARGET})\n"
        for before, after in ((options, ""), (hardening, ""), (options + hardening,
                                                               hardening + options),
                              (hardening, "# " + hardening),
                              (hardening, hardening.replace(TARGET, "another"))):
            with self.subTest(after=after):
                self.assertEqual(self.findings_after(lists, before, after),
                                 [f"{TARGET} is not hardened after its options"])

    def test_a_target_refuses_an_unchecked_library(self):
        refusal = [f"{TARGET} does not refuse an unchecked library"]
        self.assertEqual(self.findings_with({f"{FOLDER}/View.cpp": ""}), refusal)
        self.assertEqual(self.findings_with({f"{FOLDER}/View.cpp": f"// {CHECKED_LIBRARY}\n"}),
                         refusal)
        self.assertEqual(self.findings_with({f"{FOLDER}/View.cpp": "",
                                             f"{FOLDER}/View.h": f"{CHECKED_LIBRARY}\n"}), refusal)

    def test_a_target_links_only_the_base_library_and_its_like(self):
        lists = f"{FOLDER}/CMakeLists.txt"
        link = f"PUBLIC {BASE_LIBRARY}"
        self.assertEqual(self.findings_after(lists, link, f"PUBLIC gdl::{TARGET}"), [])
        self.assertEqual(self.findings_after(lists, link, f"{link} PRIVATE gdl::engine"),
                         [f"{TARGET} links gdl::engine"])
        self.assertEqual(self.findings_with({"src/engine/CMakeLists.txt": (
            f"target_link_libraries({TARGET}\n    PRIVATE nlohmann_json::nlohmann_json)\n")}),
                         [f"{TARGET} links nlohmann_json::nlohmann_json"])

    def test_a_target_gets_nothing_through_another_command(self):
        lists = f"{FOLDER}/CMakeLists.txt"
        for name in (lists, "src/engine/CMakeLists.txt", "CMakeLists.txt"):
            for command, words in (("target_sources", f"{TARGET} PRIVATE ../Outside.cpp"),
                                   ("set_property", f"TARGET {TARGET} APPEND PROPERTY SOURCES "
                                                    "../Outside.cpp"),
                                   ("TARGET_LINK_LIBRARIES", f"{TARGET} PRIVATE gdl::engine")):
                with self.subTest(name=name, command=command):
                    self.assertEqual(
                        self.findings_with({name: f"{TREE[name]}{command}({words})\n"}),
                        [f"{name} names {TARGET} in {command}"])
            for command in ("link_libraries", "LINK_LIBRARIES"):
                with self.subTest(name=name, command=command):
                    self.assertEqual(
                        self.findings_with({name: f"{command}(gdl::engine)\n{TREE[name]}"}),
                        [f"{name} calls link_libraries"])
        for call in (f"get_target_property(NAME gdl::{TARGET} NAME)",
                     f"target_sources(loose PRIVATE {TARGET}.cpp)",
                     f'set_target_properties({TARGET} PROPERTIES FOLDER "engine")'):
            with self.subTest(call=call):
                self.assertEqual(self.findings_with({"tests/AddonTests.cmake": f"{call}\n"}), [])

    def test_only_a_target_that_calls_an_outside_function_links_the_base_library(self):
        with mock.patch.dict(OUTSIDE_HEADERS, clear=True):
            self.assertEqual(self.findings_with({}), [f"{TARGET} links {BASE_LIBRARY}"])

    def test_a_second_hardened_folder_is_held_beside_the_first(self):
        second = {READER_FOLDER: READER_TARGET}
        reader = sound_folder(READER_FOLDER, READER_TARGET, f"gdl::{TARGET}", "Word")
        self.assertEqual(self.findings_with(reader, second), [])
        self.assertEqual(self.findings_with({**reader, f"{READER_FOLDER}/Loose.h": ""}, second),
                         [f"{READER_FOLDER}/Loose.h is not built"])
        self.assertEqual(self.findings_with(
            sound_folder(READER_FOLDER, READER_TARGET, BASE_LIBRARY, "Word"), second),
                         [f"{READER_TARGET} links {BASE_LIBRARY}"])

    def test_the_library_around_the_readers_stays_apart_from_the_engine(self):
        links = words_of("\n".join(build_files(ROOT).values()), "target_link_libraries",
                         "engine_addons")
        self.assertEqual(links, ["PUBLIC", f"gdl::{READER_TARGET}", BASE_LIBRARY])

    def test_no_other_build_file_changes_the_checked_mode(self):
        for macro in ("_MSVC_STL_HARDENING", "_MSVC_STL_HARDENING_SPAN", "_ITERATOR_DEBUG_LEVEL",
                      "_GLIBCXX_ASSERTIONS", "_LIBCPP_HARDENING_MODE", "_MSVC_STL_DOOM_FUNCTION",
                      "_MSVC_STL_USE_ABORT_AS_DOOM_FUNCTION"):
            for name in ("CMakePresets.json", "tests/AddonTests.cmake", "tools/CMakeLists.txt",
                         "src/engine/CMakeLists.txt"):
                with self.subTest(macro=macro, name=name):
                    self.assertEqual(self.findings_with({name: f'"-D{macro}=0"\n'}),
                                     [f"{name} names {macro}"])
        for macro in ("_MSVC_STL_DOOM_FUNCTION", "_MSVC_STL_USE_ABORT_AS_DOOM_FUNCTION"):
            with self.subTest(macro=macro):
                self.assertEqual(
                    self.findings_with({HARDENING_MODULE: f"{TREE[HARDENING_MODULE]}{macro}\n"}),
                    [f"{HARDENING_MODULE} names {macro}"])

    def test_the_checked_mode_keeps_its_definitions_and_its_option_is_off(self):
        for definition in CHECKED_MODE:
            with self.subTest(definition=definition):
                self.assertEqual(self.findings_after(HARDENING_MODULE, definition, ""),
                                 [f"{HARDENING_MODULE} does not define {definition}"])
        self.assertEqual(self.findings_after("CMakeLists.txt", " OFF)", " ON)"),
                         ["GDL_HARDEN_ALL is not off by default"])


if __name__ == "__main__":
    unittest.main()
