"""launcher.py package makes a launcher file that installs this tree's game: the release game's
runtime appended to the launcher program and read back as the launcher reads it, from a checkout
or from a tree without git, and never over a file it did not make. The programs are the launcher
tests' tiny PE, which is never run; a stand-in answers for the headless program's check."""

import contextlib
import hashlib
import io
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import launcher  # noqa: E402
import launcher_file  # noqa: E402
import payload  # noqa: E402
import release  # noqa: E402

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                     .read_text(encoding="utf-8"))
TINY_PE = bytes.fromhex(VECTORS["programs"]["pe"])
VERSION = "1.0.0-beta"
SYSTEM = "windows-x64"
VERIFIED = f"Verified {VERSION} ({SYSTEM})"
DATA_FILES = ("data/config.json", "data/text/en.json", "data/licenses/lz4.txt")


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_files(root: pathlib.Path, names) -> None:
    for name in names:
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("{}", encoding="utf-8")


def fake_runtime(folder: pathlib.Path, commit: str, version: str = VERSION,
                 system: str = SYSTEM) -> pathlib.Path:
    """A small runtime zip as make_payload writes one, of a game that is only a few bytes."""
    files = []
    for name, content in {"gauntlet.exe": b"game", "VERSION": version.encode(),
                          "portable.flag": b"", "data/config.json": b"{}"}.items():
        source = folder / "inputs" / name
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_bytes(content)
        files.append((source, name))
    runtime = folder / payload.RUNTIME_SECTION
    release.make_payload(runtime, files, version, commit, system, "gauntlet.exe")
    return runtime


def headless_stand_in(command, **_options):
    """Answers --check-payload as the headless program does: from the runtime its own file
    carries, read as the launcher reads it."""
    record = payload.runtime_build_info(pathlib.Path(command[0]))
    report = f"Verified {record['version']} ({record['platform']})\nFeatures: none\n"
    return subprocess.CompletedProcess(command, 0, report, "")


class SourceTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl package source ")
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        write_files(self.root, DATA_FILES)

    def git_answers(self, changes: str):
        """A git that sees `self.root` as a checkout at abc123 holding `changes`."""
        answers = {("rev-parse", "--show-toplevel"): f"{self.root}\n",
                   ("rev-parse", "HEAD"): "abc123\n",
                   ("status", "--porcelain"): changes,
                   ("ls-files", "data"): "data/config.json\ndata/text/en.json\n"}
        return lambda _root, *arguments: answers.get(arguments)

    def test_a_tree_without_git_is_named_source_and_carries_all_its_data(self):
        self.assertFalse(launcher_file.is_checkout(self.root))
        self.assertEqual(launcher_file.source_commit(self.root), launcher_file.SOURCE_COMMIT)
        self.assertEqual(launcher_file.tracked_data(self.root), set(DATA_FILES))

    def test_a_machine_without_git_reads_the_tree_as_one_without_git(self):
        with mock.patch.object(launcher_file.subprocess, "run", side_effect=FileNotFoundError):
            self.assertIsNone(launcher_file.git_output(self.root, "rev-parse", "HEAD"))
            self.assertEqual(launcher_file.source_commit(self.root), "source")
            self.assertEqual(launcher_file.tracked_data(self.root), set(DATA_FILES))

    def test_a_tree_inside_another_checkout_is_no_checkout(self):
        inside = self.root / "inner"
        write_files(inside, DATA_FILES[:1])
        answers = {("rev-parse", "--show-toplevel"): f"{self.root}\n",
                   ("rev-parse", "HEAD"): "abc123\n", ("status", "--porcelain"): ""}
        with mock.patch.object(launcher_file, "git_output",
                               side_effect=lambda _root, *arguments: answers.get(arguments)):
            self.assertFalse(launcher_file.is_checkout(inside))
            self.assertEqual(launcher_file.source_commit(inside), "source")
            self.assertEqual(launcher_file.tracked_data(inside), {"data/config.json"})

    def test_a_checkout_is_named_by_its_head_and_marked_when_changed(self):
        for changes, commit in (("", "abc123"), (" M data/config.json\n", "abc123-dirty"),
                                ("?? notes.txt\n", "abc123-dirty")):
            with self.subTest(changes=changes), mock.patch.object(
                    launcher_file, "git_output", side_effect=self.git_answers(changes)):
                self.assertTrue(launcher_file.is_checkout(self.root))
                self.assertEqual(launcher_file.source_commit(self.root), commit)

    def test_a_checkout_carries_only_the_data_git_tracks(self):
        with mock.patch.object(launcher_file, "git_output", side_effect=self.git_answers("")):
            self.assertEqual(launcher_file.tracked_data(self.root),
                             {"data/config.json", "data/text/en.json"})

    @unittest.skipUnless(shutil.which("git") and (ROOT / ".git").exists(), "not a git checkout")
    def test_this_checkout_is_named_by_its_head(self):
        head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
        self.assertTrue(launcher_file.is_checkout(ROOT))
        self.assertIn(launcher_file.source_commit(ROOT), (head, head + "-dirty"))
        self.assertIn("data/config.json", launcher_file.tracked_data(ROOT))


class GameBuildTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl package game ")
        self.addCleanup(temporary.cleanup)
        self.binary = pathlib.Path(temporary.name)

    def build(self, configured: bool, tests: bool, reported: str = VERSION):
        with mock.patch.object(release, "build_folder", return_value=self.binary), \
                mock.patch.object(release, "configured", return_value=configured), \
                mock.patch.object(release.devenv, "release_preset",
                                  return_value="windows-ninja-release"), \
                mock.patch.object(release.subprocess, "check_output",
                                  return_value=reported + "\n"), \
                mock.patch.object(launcher_file.devenv, "run") as run:
            result = launcher_file.build_game(SYSTEM, VERSION, tests)
        return result, [call.args[0] for call in run.call_args_list]

    def test_a_folder_configured_as_a_release_builds_the_game_alone(self):
        (binary, executable), commands = self.build(configured=True, tests=False)
        self.assertEqual(commands, [["cmake", "--build", str(self.binary), "--target", "gauntlet"]])
        self.assertEqual((binary, executable), (self.binary, release.game_executable(self.binary)))

    def test_a_folder_not_configured_so_is_configured_as_a_release_first(self):
        _, commands = self.build(configured=False, tests=False)
        self.assertEqual(commands[0][:5], ["cmake", "--preset", "windows-ninja-release", "--fresh",
                                           "-B"])
        self.assertIn("-DGDL_EMBED_DISC_ICON=OFF", commands[0])
        self.assertEqual(commands[1:], [["cmake", "--build", str(self.binary), "--target",
                                         "gauntlet"]])

    def test_the_unit_tests_are_built_and_run_when_asked(self):
        _, commands = self.build(configured=True, tests=True)
        self.assertEqual(commands, [
            ["cmake", "--build", str(self.binary), "--target", "gauntlet", "tests"],
            ["ctest", "--test-dir", str(self.binary), "-LE", "gpu|assets|unpacked",
             "--output-on-failure"]])

    def test_a_game_of_another_version_is_refused(self):
        with self.assertRaisesRegex(ValueError, "differs from VERSION"):
            self.build(configured=True, tests=False, reported="0.9.0")


class LauncherFileTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl package file ")
        self.addCleanup(temporary.cleanup)
        self.folder = pathlib.Path(temporary.name)
        self.program = self.folder / "gdl-launcher.exe"
        self.headless = self.folder / "gdl-launcher-headless.exe"
        for program in (self.program, self.headless):
            program.write_bytes(TINY_PE)
        self.output = self.folder / "package" / launcher_file.output_name(VERSION, SYSTEM)

    def make(self, commit: str = "abc123", check=headless_stand_in, version: str = VERSION):
        """Makes the launcher file of a small runtime that names `commit`, the headless program's
        check answered by `check`."""
        def runtime(_binary, _executable, staging, runtime_version, system):
            return fake_runtime(staging, commit, runtime_version, system)
        with mock.patch.object(launcher_file, "make_runtime", side_effect=runtime), \
                mock.patch.object(launcher_file.subprocess, "run", side_effect=check):
            return launcher_file.make_launcher_file(self.folder, self.folder / "gauntlet.exe",
                                                    self.program, self.headless, self.output,
                                                    version, SYSTEM)

    def assert_only_the_launcher_file(self):
        self.assertEqual(sorted(path.name for path in self.output.parent.iterdir()),
                         [self.output.name, self.output.name + ".sha256"])

    def test_names_follow_the_release_names(self):
        self.assertEqual(launcher_file.output_name("1.0.0-beta", "windows-x64"),
                         "GauntletDarkLegacy-1.0.0-beta-windows-x64.exe")
        self.assertEqual(launcher_file.output_name("1.0.0", "linux-x64"),
                         "GauntletDarkLegacy-1.0.0-linux-x64")

    def test_the_runtime_is_packed_and_read_back_as_the_launcher_reads_it(self):
        self.assertEqual(self.make(), VERIFIED)
        written = self.output.read_bytes()
        self.assertEqual(written[:len(TINY_PE)], TINY_PE)
        found = payload.read_sections(self.output, verify=True)
        self.assertEqual(found.program_length, len(TINY_PE))
        (section,) = found.sections
        self.assertEqual(section.name, payload.RUNTIME_SECTION)
        with zipfile.ZipFile(io.BytesIO(written[section.offset:section.offset + section.size])) \
                as archive:
            self.assertEqual(archive.read("gauntlet.exe"), b"game")
            record = json.loads(archive.read("build-info.json"))
        self.assertEqual((record["version"], record["platform"], record["commit"]),
                         (VERSION, SYSTEM, "abc123"))
        self.assertEqual(payload.runtime_build_info(self.output), record)
        self.assertEqual(
            (self.output.parent / (self.output.name + ".sha256")).read_text(encoding="ascii"),
            f"{sha256(self.output)}  {self.output.name}\n")
        self.assertTrue(launcher_file.made_here(self.output))
        self.assert_only_the_launcher_file()

    def test_a_launcher_file_this_command_made_is_replaced(self):
        self.make("first")
        self.make("second")
        self.assertEqual(payload.runtime_build_info(self.output)["commit"], "second")
        self.assertTrue(launcher_file.made_here(self.output))
        self.assert_only_the_launcher_file()

    def test_a_file_it_did_not_make_is_refused_and_kept(self):
        self.output.parent.mkdir()
        self.output.write_bytes(b"someone else's file")
        with self.assertRaisesRegex(ValueError, "not a launcher file this command made"):
            launcher_file.claim(self.output)
        with self.assertRaisesRegex(ValueError, "not a launcher file this command made"):
            self.make()
        self.assertEqual(self.output.read_bytes(), b"someone else's file")
        self.assertEqual([path.name for path in self.output.parent.iterdir()], [self.output.name])

    def test_a_file_changed_since_it_was_made_is_refused(self):
        self.make()
        with self.output.open("ab") as stream:
            stream.write(b"!")
        with self.assertRaisesRegex(ValueError, "changed since"):
            self.make()

    def test_a_runtime_of_another_version_or_system_is_refused(self):
        packed = self.folder / "packed.exe"
        payload.append_sections(self.program, packed,
                                [(payload.RUNTIME_SECTION, fake_runtime(self.folder, "abc123"))])
        launcher_file.check_sections(packed, VERSION, SYSTEM)
        for version, system in ((VERSION, "linux-x64"), ("1.0.1", SYSTEM)):
            with self.subTest(version=version, system=system), \
                    self.assertRaisesRegex(ValueError, "not of"):
                launcher_file.check_sections(packed, version, system)

    def test_a_program_carrying_other_sections_is_refused(self):
        packed = self.folder / "packed.exe"
        extra = self.folder / "extra.bin"
        extra.write_bytes(b"extra")
        payload.append_sections(self.program, packed,
                                [(payload.RUNTIME_SECTION, fake_runtime(self.folder, "abc123")),
                                 ("extra", extra)])
        with self.assertRaisesRegex(ValueError, "not the runtime alone"):
            launcher_file.check_sections(packed, VERSION, SYSTEM)

    def test_the_headless_check_must_pass_before_anything_is_written(self):
        refusals = (
            lambda command, **_: subprocess.CompletedProcess(
                command, 3, "", "error: E_PAYLOAD (incomplete): no build-info.json"),
            lambda command, **_: subprocess.CompletedProcess(
                command, 0, "Verified 0.9.0 (windows-x64)\nFeatures: none\n", ""),
            lambda command, **_: subprocess.CompletedProcess(command, 0, "", ""),
        )
        for check in refusals:
            with self.subTest(check=check), \
                    self.assertRaisesRegex(ValueError, "refuses the runtime"):
                self.make(check=check)
            self.assertFalse(self.output.exists())
            self.assertEqual(list(self.output.parent.iterdir()), [])

    def test_the_headless_check_reads_a_copy_carrying_the_same_runtime(self):
        checked = []

        def check(command, **options):
            twin = pathlib.Path(command[0])
            checked.append((twin.name, command[1:], options.get("timeout"),
                            twin.read_bytes()[:len(TINY_PE)]))
            return headless_stand_in(command)
        self.make(check=check)
        self.assertEqual(checked, [(self.headless.name, ["--check-payload"],
                                    launcher_file.CHECK_TIMEOUT, TINY_PE)])
        self.assert_only_the_launcher_file()


class CommandTests(unittest.TestCase):
    def setUp(self):
        self.recorder = mock.MagicMock()
        tools = self.recorder.tools
        tools.release.system_name.return_value = SYSTEM
        tools.release.version.return_value = VERSION
        tools.output_name.side_effect = launcher_file.output_name
        self.binary = pathlib.Path("build/release-windows-x64")
        self.executable = self.binary / "bin" / "gauntlet.exe"
        tools.build_game.return_value = (self.binary, self.executable)
        tools.make_launcher_file.return_value = VERIFIED
        self.output = launcher.PACKAGE_FOLDER / launcher_file.output_name(VERSION, SYSTEM)

    def package(self, codes=(0, 0), tests: bool = False):
        """The package command's exit code and output, cargo's builds exiting with `codes`."""
        self.recorder.run.side_effect = list(codes)
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(launcher, "release_tools", return_value=self.recorder.tools), \
                mock.patch.object(launcher, "environment",
                                  return_value={"PATH": "", "TAURI_CONFIG": "{}"}), \
                mock.patch.object(launcher, "run", self.recorder.run), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = launcher.package_launcher(tests)
        return code, out.getvalue(), err.getvalue()

    def steps(self):
        return [(name, call.args) for name, call in
                ((call[0], call) for call in self.recorder.mock_calls)
                if name in ("tools.claim", "tools.build_game", "run", "tools.make_launcher_file")]

    def test_the_command_line_names_the_package_and_its_test_build(self):
        for argv, tests in ((["package"], False), (["package", "--tests"], True)):
            with self.subTest(argv=argv), \
                    mock.patch.object(launcher, "stop_on_signals"), \
                    mock.patch.object(launcher, "package_launcher", return_value=0) as package:
                self.assertEqual(launcher.main(argv), 0)
            package.assert_called_once_with(tests)

    def test_the_package_module_is_the_release_scripts_one(self):
        self.assertIs(launcher.release_tools(), launcher_file)

    def test_the_game_then_each_program_is_built_and_then_packed(self):
        code, out, _ = self.package(tests=True)
        self.assertEqual(code, 0)
        programs = launcher.RELEASE_PROGRAMS
        self.assertEqual(self.steps(), [
            ("tools.claim", (self.output,)),
            ("tools.build_game", (SYSTEM, VERSION, True)),
            ("run", (["cargo", "build", "--locked", "--package", "gdl-launcher", "--release"],
                     {"PATH": ""})),
            ("run", (["cargo", "build", "--locked", "--package", "gdl-launcher-headless",
                      "--release"], {"PATH": ""})),
            ("tools.make_launcher_file", (self.binary, self.executable,
                                          programs / launcher.WINDOW_PROGRAM,
                                          programs / launcher.HEADLESS_PROGRAM, self.output,
                                          VERSION, SYSTEM)),
        ])
        self.assertEqual(out.splitlines(), [VERIFIED, f"Launcher file: {self.output}",
                                            launcher.PACKAGE_NEXT_STEP])

    def test_a_failed_program_build_packs_nothing(self):
        code, out, _ = self.package(codes=(101,))
        self.assertEqual(code, 101)
        self.assertEqual([name for name, _ in self.steps()],
                         ["tools.claim", "tools.build_game", "run"])
        self.assertEqual(out, "")

    def test_a_file_in_the_way_is_refused_before_anything_is_built(self):
        self.recorder.tools.claim.side_effect = ValueError("in the way")
        code, out, err = self.package()
        self.assertEqual(code, 1)
        self.assertEqual([name for name, _ in self.steps()], ["tools.claim"])
        self.assertEqual((out, err), ("", "package: in the way\n"))

    def test_a_failed_check_is_reported_without_a_launcher_file(self):
        self.recorder.tools.make_launcher_file.side_effect = subprocess.TimeoutExpired("twin", 120)
        code, out, err = self.package()
        self.assertEqual(code, 1)
        self.assertEqual(out, "")
        self.assertIn("package: ", err)


if __name__ == "__main__":
    unittest.main()
