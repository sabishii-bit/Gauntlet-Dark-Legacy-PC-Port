import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import devenv
import release

BASES = {"linux-sanitize": "linux-ninja-debug", "windows-sanitize": "windows-ninja-release"}
SETTINGS = {"GDL_SANITIZE": "ON", "CMAKE_CXX_SCAN_FOR_MODULES": "OFF", "GDL_LEGENDS_AUDIO": "OFF",
            "GDL_ENABLE_NETPLAY": "OFF", "GDL_EMBED_DISC_ICON": "OFF"}
SANITIZERS = "-fsanitize=address,undefined,float-cast-overflow"
FLAGS = {
    "MSVC": {"compile": ["/fsanitize=address"],
             "define": ["_DISABLE_VECTOR_ANNOTATION", "_DISABLE_STRING_ANNOTATION"],
             "link": ["/debug", "/INCREMENTAL:NO"]},
    "GNU": {"compile": [SANITIZERS, "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", "-O1"],
            "define": ["_GLIBCXX_SANITIZE_VECTOR"],
            "link": [SANITIZERS]}}


class SanitizerPresetTests(unittest.TestCase):
    def setUp(self):
        self.presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        self.configured = {preset["name"]: preset for preset in self.presets["configurePresets"]}

    def test_each_system_has_a_preset_on_its_base_with_the_option_on(self):
        for name, base in BASES.items():
            with self.subTest(name=name):
                self.assertEqual(self.configured[name]["inherits"], base)
                self.assertEqual(self.configured[name]["cacheVariables"], SETTINGS)

    def test_no_other_preset_is_sanitized(self):
        self.assertEqual({name for name in self.configured
                          if "GDL_SANITIZE" in release.preset_cache_variables(name)}, set(BASES))

    def test_a_sanitized_tree_builds_the_reader_tests_alone(self):
        for name in BASES:
            with self.subTest(name=name):
                self.assertEqual([preset for preset in self.presets["buildPresets"]
                                  if preset["configurePreset"] == name],
                                 [{"name": name, "configurePreset": name,
                                   "targets": ["addonreadertests"]}])
                self.assertNotIn(name, [preset["configurePreset"]
                                        for preset in self.presets["testPresets"]])

    def test_no_script_or_workflow_builds_a_sanitized_tree_unasked(self):
        for windows in (True, False):
            with mock.patch("devenv.WINDOWS", windows):
                self.assertFalse({devenv.default_preset(), devenv.release_preset()} & set(BASES))
        workflows = sorted((ROOT / ".github" / "workflows").glob("*.yml"))
        self.assertTrue(workflows)
        for workflow in workflows:
            for name in BASES:
                with self.subTest(workflow=workflow.name, name=name):
                    self.assertNotIn(name, workflow.read_text(encoding="utf-8"))

    def test_the_flags_reach_every_target(self):
        text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        steps = re.findall(r"^\s*(project|include\(GdlSanitizers\)|gdl_apply_sanitizers\(\)"
                           r"|add_subdirectory)", text, re.MULTILINE)
        self.assertEqual(steps[:4], ["project", "include(GdlSanitizers)", "gdl_apply_sanitizers()",
                                     "add_subdirectory"])


@unittest.skipUnless(shutil.which("cmake"), "CMake is required for script-only contract checks")
class SanitizerFlagTests(unittest.TestCase):
    def tree_settings(self, compiler, option):
        with tempfile.TemporaryDirectory(prefix="sanitizer-flags-") as temporary:
            script = pathlib.Path(temporary) / "flags.cmake"
            recorders = "".join(
                f'function({command})\n'
                '    foreach(setting IN LISTS ARGN)\n'
                f'        message("{kind} ${{setting}}")\n'
                '    endforeach()\n'
                'endfunction()\n'
                for command, kind in (("add_compile_options", "compile"),
                                      ("add_compile_definitions", "define"),
                                      ("add_link_options", "link")))
            script.write_text(
                'cmake_minimum_required(VERSION 3.30)\n' + recorders +
                f'include("{(ROOT / "cmake" / "GdlSanitizers.cmake").as_posix()}")\n'
                f'set(MSVC {"TRUE" if compiler == "MSVC" else "FALSE"})\n'
                f'{option}\n'
                'gdl_apply_sanitizers()\n',
                encoding="utf-8")
            result = subprocess.run([shutil.which("cmake"), "-P", str(script)], cwd=temporary,
                                    capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        settings = {}
        for line in result.stderr.splitlines():
            kind, setting = line.split(" ", 1)
            settings.setdefault(kind, []).append(setting)
        return settings

    def test_each_compiler_gets_its_flags(self):
        for compiler, flags in FLAGS.items():
            with self.subTest(compiler=compiler):
                self.assertEqual(self.tree_settings(compiler, "set(GDL_SANITIZE ON)"), flags)

    def test_nothing_is_sanitized_without_the_option(self):
        for compiler in FLAGS:
            for option in ("set(GDL_SANITIZE OFF)", "unset(GDL_SANITIZE)"):
                with self.subTest(compiler=compiler, option=option):
                    self.assertEqual(self.tree_settings(compiler, option), {})


if __name__ == "__main__":
    unittest.main()
