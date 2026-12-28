import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
TESTS = ROOT / "tests"
SHARED = "GDL_PLAY_SCENE_TESTS"
PROGRAMS = ("tests", "playerformtests", "simulationtests")
FIXTURE = '#include "PlaySceneFixture.h"'


def cmake_text():
    return "\n".join((TESTS / name).read_text(encoding="utf-8")
                     for name in ("CMakeLists.txt", "UnitTests.cmake", "AddonTests.cmake"))


def shared_list(text):
    match = re.search(rf"set\({SHARED}\s+([^)]*)\)", text)
    return match.group(1).split() if match else []


def program_sources(text, program):
    match = re.search(rf"add_executable\({program}\s+([^)]*)\)", text)
    return match.group(1).split() if match else []


def fixture_users():
    sources = (TESTS / "game/scenes").glob("*.cpp")
    return sorted(source.relative_to(TESTS).as_posix() for source in sources
                  if FIXTURE in source.read_text(encoding="utf-8"))


class PlaySceneTestListTests(unittest.TestCase):
    def test_the_list_holds_every_file_built_on_the_play_scene_fixture(self):
        users = fixture_users()
        self.assertTrue(users)
        self.assertEqual(sorted(shared_list(cmake_text())), users)

    def test_the_suite_and_the_focused_programs_build_the_whole_list(self):
        text = cmake_text()
        for program in PROGRAMS:
            with self.subTest(program=program):
                self.assertIn(f"${{{SHARED}}}", program_sources(text, program))

    def test_no_file_of_the_list_is_named_anywhere_else(self):
        text = cmake_text()
        words = re.findall(r"[^\s()]+", text)
        for name in shared_list(text):
            with self.subTest(name=name):
                self.assertEqual(words.count(name), 1)


if __name__ == "__main__":
    unittest.main()
