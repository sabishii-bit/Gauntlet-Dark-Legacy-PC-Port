import contextlib
import io
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "checks"))
import addon_reader_sanitized
from test_hardened_sources import HARDENED_FOLDERS
from test_isolated_tree_builder import write_cache
from test_sanitizer_presets import BASES

REPORTS = {"ASAN_OPTIONS": "handle_abort=1:detect_stack_use_after_return=1",
           "UBSAN_OPTIONS": "print_stacktrace=1"}


class TemporaryRootTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name).resolve()
        self.replace(addon_reader_sanitized.devenv, "ROOT", self.root)

    def replace(self, owner, name, value):
        patch = mock.patch.object(owner, name, value)
        patch.start()
        self.addCleanup(patch.stop)

    def exit_code(self, *arguments):
        self.output, self.errors = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(self.output), contextlib.redirect_stderr(self.errors):
            try:
                code = addon_reader_sanitized.main(list(arguments))
            except SystemExit as ending:
                code = ending.code
        return code if isinstance(code, int) else 1


class CommandTests(TemporaryRootTests):
    def test_the_reader_tests_are_built_alone_in_a_tree_of_their_own_and_started_directly(self):
        for preset in BASES:
            with self.subTest(preset=preset):
                isolated = self.root / "build" / preset
                configure, compile_program, program = addon_reader_sanitized.commands(
                    self.root, preset, 2)
                self.assertEqual(configure[:5], ["cmake", "--preset", preset, "-B", str(isolated)])
                self.assertIn(f"-DGDL_ASSET_DIR={isolated / 'no-assets'}", configure)
                self.assertIn(f"-DVCPKG_INSTALLED_DIR={isolated / 'vcpkg_installed'}", configure)
                self.assertEqual(compile_program, ["cmake", "--build", str(isolated), "--target",
                                                   "addonreadertests", "--parallel", "2"])
                self.assertEqual(program, [str(isolated / "bin" / (
                    "addonreadertests" + addon_reader_sanitized.build.EXE))])
        self.assertEqual(list(self.root.iterdir()), [])

    def test_the_dependency_tree_of_the_ordinary_preset_is_reused_and_left_alone(self):
        for preset, ordinary in BASES.items():
            with self.subTest(preset=preset):
                binary = write_cache(self.root, ordinary)
                installed = binary / "vcpkg_installed"
                (installed / "x64-linux/include").mkdir(parents=True)
                (installed / "vcpkg").mkdir()
                (installed / "vcpkg/status").write_text("Package: catch2\n", encoding="utf-8")
                before = (binary / "CMakeCache.txt").read_bytes()
                configure = addon_reader_sanitized.commands(self.root, preset, 4)[0]
                self.assertEqual(configure[-2:], [f"-DVCPKG_INSTALLED_DIR={installed}",
                                                  "-DVCPKG_MANIFEST_INSTALL=OFF"])
                self.assertEqual((binary / "CMakeCache.txt").read_bytes(), before)

    def test_each_system_has_its_preset(self):
        for windows, preset in ((True, "windows-sanitize"), (False, "linux-sanitize")):
            with self.subTest(preset=preset), \
                    mock.patch.object(addon_reader_sanitized.devenv, "WINDOWS", windows):
                self.assertEqual(addon_reader_sanitized.default_preset(), preset)


class RunTests(TemporaryRootTests):
    def setUp(self):
        super().setUp()
        self.replace(addon_reader_sanitized.devenv, "environment",
                     lambda: {"PATH": "tools", "ASAN_OPTIONS": "detect_leaks=0",
                              "GDL_ADDON_MUTANTS": "7", "GDL_ADDON_SEED": "8"})
        self.replace(addon_reader_sanitized.devenv, "resolve", lambda command: command)
        self.endings = []
        self.started = []
        self.replace(addon_reader_sanitized.devenv.subprocess, "run", self.start)

    def start(self, command, **settings):
        self.started.append((command, settings))
        ending = self.endings.pop(0) if self.endings else 0
        if isinstance(ending, Exception):
            raise ending
        return subprocess.CompletedProcess(command, ending)

    def test_the_program_runs_once_with_full_reports_and_a_time_limit(self):
        self.assertEqual(self.exit_code("--preset", "linux-sanitize", "--jobs", "3"), 0)
        self.assertEqual([command for command, _ in self.started],
                         addon_reader_sanitized.commands(self.root, "linux-sanitize", 3))
        self.assertEqual([settings.get("timeout") for _, settings in self.started],
                         [None, None, 400])
        self.assertEqual(self.started[2][1]["env"], {"PATH": "tools", **REPORTS})

    def test_a_run_with_a_number_of_mutants_ends_only_at_a_limit_it_is_given(self):
        for arguments, limit in ((("--seed", "5"), 400),
                                 (("--mutants", "9"), None),
                                 (("--mutants", "9", "--seed", "5"), None),
                                 (("--time-limit", "7"), 7),
                                 (("--seed", "5", "--time-limit", "7"), 7),
                                 (("--mutants", "9", "--time-limit", "7"), 7)):
            with self.subTest(arguments=arguments):
                self.started.clear()
                self.assertEqual(self.exit_code(*arguments), 0)
                self.assertEqual([settings.get("timeout") for _, settings in self.started],
                                 [None, None, limit])

    def test_the_mutation_run_is_changed_only_when_asked(self):
        for arguments, asked in (((), {}),
                                 (("--mutants", "9"), {"GDL_ADDON_MUTANTS": "9"}),
                                 (("--seed", "20261228"), {"GDL_ADDON_SEED": "20261228"}),
                                 (("--mutants", "9", "--seed", "5"),
                                  {"GDL_ADDON_MUTANTS": "9", "GDL_ADDON_SEED": "5"})):
            with self.subTest(arguments=arguments):
                self.started.clear()
                self.assertEqual(self.exit_code(*arguments), 0)
                self.assertEqual(self.started[2][1]["env"], {"PATH": "tools", **REPORTS, **asked})
        for option in ("--mutants", "--seed", "--time-limit"):
            for value in ("0", "-1", "many"):
                with self.subTest(option=option, value=value):
                    self.started.clear()
                    self.assertEqual(self.exit_code(option, value), 2)
                    self.assertEqual(self.started, [])

    def test_a_failed_step_or_an_endless_run_ends_in_one(self):
        for steps, endings in ((1, [1]), (2, [0, 2]), (3, [0, 0, 1]), (3, [0, 0, -6]),
                               (3, [0, 0, subprocess.TimeoutExpired(["addonreadertests"], 400)])):
            with self.subTest(endings=endings):
                self.started.clear()
                self.endings = list(endings)
                self.assertEqual(self.exit_code(), 1)
                self.assertEqual(len(self.started), steps)

    def test_a_foreign_cache_is_refused_before_anything_starts(self):
        for preset, ordinary in BASES.items():
            for foreign in (ordinary, preset):
                with self.subTest(preset=preset, foreign=foreign):
                    write_cache(self.root, ordinary)
                    write_cache(self.root, preset)
                    write_cache(self.root, foreign, CMAKE_HOME_DIRECTORY=str(self.root / "other"))
                    self.assertEqual(self.exit_code("--preset", preset), 2)
                    self.assertIn("Not this project's Ninja cache", self.errors.getvalue())
                    self.assertEqual(self.started, [])


class DueTests(TemporaryRootTests):
    def setUp(self):
        super().setUp()
        environment = {name: value for name, value in os.environ.items()
                       if not name.startswith("GIT_")}
        patch = mock.patch.dict(os.environ, {
            **environment, "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_CEILING_DIRECTORIES": str(self.root.parent)}, clear=True)
        patch.start()
        self.addCleanup(patch.stop)
        self.replace(addon_reader_sanitized.devenv, "run",
                     mock.Mock(side_effect=AssertionError("nothing is built")))

    def git(self, *arguments):
        subprocess.run(["git", "-c", "user.name=Tester", "-c", "user.email=tester@example.invalid",
                        *arguments], cwd=self.root, capture_output=True, check=True)

    def commit(self, path, text):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
        self.git("add", path)
        self.git("commit", "-m", f"Write {path}")

    def test_a_change_in_a_hardened_folder_since_the_last_tag_is_due(self):
        self.git("init")
        for folder in HARDENED_FOLDERS:
            self.commit(f"{folder}/Reader.cpp", "first")
        self.git("tag", "v1.0.0")
        self.git("tag", "-a", "v1.1.0", "-m", "Second", "HEAD")
        self.commit("src/engine/io/File.cpp", "first")
        self.assertEqual(self.exit_code("--due"), 0)
        self.assertTrue(self.output.getvalue().startswith("due=false "), self.output.getvalue())
        for number, folder in enumerate(HARDENED_FOLDERS, start=2):
            with self.subTest(folder=folder):
                self.commit(f"{folder}/Reader.cpp", "second")
                self.assertEqual(self.exit_code("--due"), 0)
                self.assertEqual(self.output.getvalue(),
                                 f"due=true (changed since v1.{number - 1}.0: {folder})\n")
                self.git("tag", "-a", f"v1.{number}.0", "-m", "Next")
                self.assertEqual(self.exit_code("--due"), 0)
                self.assertTrue(self.output.getvalue().startswith("due=false "))

    def test_without_a_tag_to_compare_with_there_is_no_answer(self):
        for repository in (False, True):
            with self.subTest(repository=repository):
                if repository:
                    self.git("init")
                    self.commit("README", "first")
                self.assertEqual(self.exit_code("--due"), 1)
                self.assertEqual(self.output.getvalue(), "")
                self.assertIn("Cannot tell", self.errors.getvalue())


class AgreementTests(unittest.TestCase):
    def test_the_script_knows_every_hardened_folder(self):
        self.assertEqual(sorted(addon_reader_sanitized.HARDENED_FOLDERS), sorted(HARDENED_FOLDERS))

    def test_the_script_knows_the_preset_that_each_sanitiser_preset_stands_on(self):
        self.assertEqual(addon_reader_sanitized.ORDINARY_PRESETS, BASES)

    def test_the_linux_job_runs_the_check_as_a_gate_after_the_ordinary_build(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        steps = workflow.split("\n  linux:\n", 1)[1].split("\n  netplay:\n", 1)[0].split("\n      - ")
        named = [step.split("\n", 1)[0] for step in steps]
        check = steps[named.index("name: Reader tests under the sanitisers")]
        self.assertEqual([line.strip() for line in check.splitlines()[1:]
                          if not line.strip().startswith("#")],
                         ["run: python3 scripts/checks/addon_reader_sanitized.py"])
        self.assertLess(named.index("name: Tools, build and unit tests"), steps.index(check))
        self.assertEqual(workflow.count("addon_reader_sanitized.py"), 1)


if __name__ == "__main__":
    unittest.main()
