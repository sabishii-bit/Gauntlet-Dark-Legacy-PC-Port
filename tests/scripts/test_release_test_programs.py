from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "release"))
import release

ROOT = Path(__file__).resolve().parents[2]


class ReleaseTestProgramTests(unittest.TestCase):
    def ctest_programs(self, folder):
        built = set(release.BUILD_TARGETS)
        commands, discovered = {}, set()
        for build_file in (*folder.rglob("CMakeLists.txt"), *folder.rglob("*.cmake")):
            text = re.sub(r"#[^\n]*", "", build_file.read_text(encoding="utf-8"))
            for target, names in re.findall(r"add_dependencies\(\s*([^\s)]+)([^)]*)\)", text):
                if target in release.BUILD_TARGETS:
                    built.update(names.split())
            for name, program in re.findall(r"add_test\(\s*NAME\s+([^\s)]+)\s+COMMAND\s+([^\s)]+)", text):
                commands[name] = program
            discovered.update(re.findall(r"catch_discover_tests\(\s*([^\s)]+)", text))
        return commands, discovered, {*commands.values(), *discovered} - built

    def test_every_ctest_program_is_built_by_the_release_targets(self):
        commands, discovered, unbuilt = self.ctest_programs(ROOT / "tests")
        self.assertIn("legends_song_timing", commands)
        self.assertIn("expansion_audio_smoke", commands)
        self.assertIn("tests", discovered)
        self.assertIn("addonreadertests", discovered)
        self.assertIn("addonstoretests", discovered)
        self.assertEqual(unbuilt, set())

    def test_a_program_that_only_a_list_file_registers_must_be_built_too(self):
        with tempfile.TemporaryDirectory(prefix="gdl release program tests ") as temporary:
            folder = Path(temporary)
            (folder / "lists").mkdir()
            (folder / "CMakeLists.txt").write_text(
                "add_dependencies(tests listed)\n# add_dependencies(tests found)\n"
                "add_dependencies(other found)\ncatch_discover_tests(reader)\n", encoding="utf-8")
            (folder / "lists" / "Programs.cmake").write_text(
                "add_dependencies(tests\n    reader)\ncatch_discover_tests(\n    found TEST_PREFIX \"found.\")\n"
                "add_test(NAME smoke COMMAND listed)\nadd_test(NAME song COMMAND added)\n", encoding="utf-8")
            self.assertEqual(self.ctest_programs(folder), (
                {"smoke": "listed", "song": "added"}, {"reader", "found"}, {"found", "added"}))


if __name__ == "__main__":
    unittest.main()
