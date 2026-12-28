import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
TESTS = ROOT / "tests"
SUPPORT = TESTS / "TestSupport.h"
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


def program_sources(text):
    named = {match.group(1): match.group(2).split()
             for match in re.finditer(r"set\((\w+)\s+([^)]*)\)", text)}
    sources = {}
    for match in re.finditer(r"add_executable\((\w+)\s+([^)]*)\)", text):
        sources.setdefault(match.group(1), []).extend(expand(match.group(2).split(), named))
    for match in re.finditer(r"target_sources\((\w+)\s+PRIVATE\s+([^)]*)\)", text):
        if match.group(1) in sources:
            sources[match.group(1)].extend(expand(match.group(2).split(), named))
    return sources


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


def directories_read(sources):
    files = set()
    for source in sources:
        if source.endswith(".cpp"):
            include_closure(TESTS / source, files)
    files.discard(SUPPORT)
    texts = [path.read_text(encoding="utf-8") for path in files]
    return {name for name, pattern in READERS.items()
            if any(pattern.search(text) for text in texts)}


class TestProgramDefinitionsTests(unittest.TestCase):
    def test_every_program_defines_the_data_directories_its_sources_read(self):
        text = cmake_text()
        programs = program_sources(text)
        for program in ("tests", "playerformtests", "simulationtests", "netplaytests"):
            self.assertIn(program, programs)
        for program, sources in programs.items():
            with self.subTest(program=program):
                self.assertLessEqual(directories_read(sources), definitions(text, program))


if __name__ == "__main__":
    unittest.main()
