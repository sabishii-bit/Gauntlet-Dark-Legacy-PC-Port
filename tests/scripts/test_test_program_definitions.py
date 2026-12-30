import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
TESTS = ROOT / "tests"
SUPPORT = TESTS / "TestSupport.h"
ONE_PROGRAM_FOLDERS = ("engine/addons", "engine/io/checked", "fixtures", "game/addons",
                       "game/menu/addons")
SET_APART = re.compile(r'\[(?:[.!][^\]"]*|serial|gpu|assets|unpacked)\]')
OWN_MACHINE = re.compile(r"\[(?:serial|gpu|assets|unpacked)\]")
READERS = {
    "GDL_TEST_ASSET_DIR": re.compile(r"\bassetOrSkip\("),
    "GDL_TEST_UNPACKED_DIR": re.compile(r"\bunpackedOrSkip\("),
    "GDL_TEST_DATA_DIR": re.compile(r"\bdataDirectory\(\)"),
}


def cmake_text():
    text = "\n".join((TESTS / name).read_text(encoding="utf-8")
                     for name in ("CMakeLists.txt", "UnitTests.cmake", "AddonTests.cmake"))
    return re.sub(r"#[^\n]*", "", text)


def expand(words, named):
    out = []
    for word in words:
        match = re.fullmatch(r"\$\{(\w+)\}", word)
        out += expand(named.get(match.group(1), []), named) if match else [word]
    return out


def declared_sources(text, declaration):
    named = {match.group(1): match.group(2).split()
             for match in re.finditer(r"set\((\w+)\s+([^)]*)\)", text)}
    sources = {}
    for match in re.finditer(declaration + r"([^)]*)\)", text):
        sources.setdefault(match.group(1), []).extend(expand(match.group(2).split(), named))
    for match in re.finditer(r"target_sources\((\w+)\s+PRIVATE\s+([^)]*)\)", text):
        if match.group(1) in sources:
            sources[match.group(1)].extend(expand(match.group(2).split(), named))
    return sources


def program_sources(text):
    return declared_sources(text, r"add_executable\((\w+)\s+")


def library_sources(text):
    return declared_sources(text, r"add_library\((\w+)\s+STATIC\s+")


def definitions(text, program):
    found = set()
    pattern = rf"target_compile_definitions\({program}\s+PRIVATE\s+([^)]*)\)"
    for match in re.finditer(pattern, text):
        found.update(re.findall(r"(GDL_TEST_\w+)=", match.group(1)))
    return found


def include_closure(path, seen):
    if path in seen or not path.is_file():
        return
    seen.add(path)
    for name in re.findall(r'#include "([^"]+)"', path.read_text(encoding="utf-8")):
        for base in (path.parent, TESTS):
            if (base / name).is_file():
                include_closure(base / name, seen)
                break


def files_reached(sources):
    files = set()
    for source in sources:
        if source.endswith(".cpp"):
            include_closure(TESTS / source, files)
    return files


def directories_read(sources):
    files = files_reached(sources) - {SUPPORT}
    texts = [path.read_text(encoding="utf-8") for path in files]
    return {name for name, pattern in READERS.items()
            if any(pattern.search(text) for text in texts)}


def one_program_test_files():
    return sorted(path.relative_to(TESTS).as_posix() for folder in ONE_PROGRAM_FOLDERS
                  for path in (TESTS / folder).rglob("*Tests.cpp"))


class TestProgramDefinitionsTests(unittest.TestCase):
    def test_every_program_defines_the_data_directories_its_sources_read(self):
        text = cmake_text()
        programs = program_sources(text)
        for program in ("tests", "playerformtests", "simulationtests", "netplaytests",
                        "addonreadertests", "addonstoretests"):
            self.assertIn(program, programs)
        for program, sources in (programs | library_sources(text)).items():
            with self.subTest(program=program):
                self.assertLessEqual(directories_read(sources), definitions(text, program))

    def test_no_case_of_the_reader_program_is_hidden_or_set_apart(self):
        files = files_reached(program_sources(cmake_text())["addonreadertests"])
        self.assertNotEqual(files, set())
        self.assertEqual([str(path) for path in sorted(files)
                          if SET_APART.search(path.read_text(encoding="utf-8"))], [])

    def test_no_case_of_the_store_program_needs_a_machine_of_its_own(self):
        files = files_reached(program_sources(cmake_text())["addonstoretests"])
        self.assertNotEqual(files, set())
        self.assertEqual([str(path) for path in sorted(files)
                          if OWN_MACHINE.search(path.read_text(encoding="utf-8"))], [])

    def test_a_tag_that_needs_a_machine_of_its_own_is_told_from_one_that_hides(self):
        for tag in ("[serial]", "[gpu]", "[assets]", "[unpacked]"):
            with self.subTest(tag=tag):
                self.assertRegex(f'TEST_CASE("a case", "[store]{tag}")', OWN_MACHINE)
        for tag in ("[.]", "[.benchmark]", "[addons]"):
            with self.subTest(tag=tag):
                self.assertNotRegex(f'TEST_CASE("a case", "[store]{tag}")', OWN_MACHINE)

    def test_a_tag_that_hides_a_case_or_sets_it_apart_is_told_from_the_others(self):
        for tag in ("[.]", "[.slow]", "[!mayfail]", "[serial]", "[gpu]", "[assets]", "[unpacked]"):
            with self.subTest(tag=tag):
                self.assertRegex(f'TEST_CASE("a case", "[package]{tag}")', SET_APART)
        for text in ('TEST_CASE("a case", "[package][mutation]")', 'holding({"shared/a[.json"})'):
            with self.subTest(text=text):
                self.assertNotRegex(text, SET_APART)

    def test_the_reader_program_is_checked_and_apart_from_the_game(self):
        text = cmake_text()
        programs = program_sources(text)
        self.assertEqual(set(programs["addonreadertests"]) & set(programs["tests"]), set())
        self.assertIn("gdl_harden_target(addonreadertests)", text)
        links = re.findall(r"target_link_libraries\(addonreadertests\s+PRIVATE\s+([^)]*)\)", text)
        self.assertEqual(set(" ".join(links).split()) & {"gdl::engine", "gdl::game"}, set())
        self.assertIn("gdl::engine_checked_io", " ".join(links).split())

    def test_the_store_program_is_apart_from_the_game(self):
        text = cmake_text()
        programs = program_sources(text)
        for other in ("tests", "addonreadertests"):
            with self.subTest(other=other):
                self.assertEqual(set(programs["addonstoretests"]) & set(programs[other]), set())
        for target in ("addonstoretests", "addonstorefixtures"):
            with self.subTest(target=target):
                links = re.findall(rf"target_link_libraries\({target}\s+([^)]*)\)", text)
                self.assertNotEqual(links, [])
                self.assertEqual(set(" ".join(links).split()) & {"gdl::engine", "gdl::game"}, set())

    def test_every_test_file_of_the_addon_folders_is_built_by_one_program(self):
        built = [source for sources in program_sources(cmake_text()).values()
                 for source in sources]
        files = one_program_test_files()
        self.assertNotEqual(files, [])
        self.assertEqual({name: built.count(name) for name in files},
                         {name: 1 for name in files})

    def test_every_test_file_outside_the_mods_is_built_by_a_program(self):
        built = {source for sources in program_sources(cmake_text()).values()
                 for source in sources}
        files = {path.relative_to(TESTS).as_posix() for path in TESTS.rglob("*Tests.cpp")
                 if path.relative_to(TESTS).parts[0] != "mods"}
        self.assertNotEqual(files, set())
        self.assertEqual(sorted(files - built), [])

    def test_no_source_of_a_fixture_library_is_built_by_a_program_too(self):
        text = cmake_text()
        libraries = library_sources(text)
        for library in ("addonfixtures", "addonstorefixtures"):
            self.assertNotEqual(libraries.get(library, []), [])
        for library, fixtures in libraries.items():
            for program, sources in program_sources(text).items():
                with self.subTest(library=library, program=program):
                    self.assertEqual(set(fixtures) & set(sources), set())

    def test_only_the_reader_program_replaces_the_allocation_functions(self):
        ledger = "fixtures/AllocationLedgerObserver.cpp"
        text = cmake_text()
        targets = program_sources(text) | library_sources(text)
        self.assertEqual([name for name, sources in sorted(targets.items()) if ledger in sources],
                         ["addonreadertests"])


if __name__ == "__main__":
    unittest.main()
