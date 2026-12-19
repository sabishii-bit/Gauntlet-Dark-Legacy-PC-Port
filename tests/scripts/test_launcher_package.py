import contextlib
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from typing import Optional
import unittest
from unittest import mock
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import entry_file  # noqa: E402
import launcher  # noqa: E402
import launcher_file  # noqa: E402
import payload  # noqa: E402
import release  # noqa: E402
from release_fixtures import fake_compiler, write_release_cache  # noqa: E402

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                     .read_text(encoding="utf-8"))
TINY_PE = bytes.fromhex(VECTORS["programs"]["pe"])
TINY_ELF = bytes.fromhex(VECTORS["programs"]["elf"])
ENTRY_FORM = (payload.WINDOW_SECTION, payload.RUNTIME_SECTION)
VERSION = "1.0.0-beta"
SYSTEM = "windows-x64"
LINUX = payload.LINUX_PLATFORM
VERIFIED = f"Verified {VERSION} ({SYSTEM})"
DATA_FILES = ("data/config.json", "data/text/en.json", "data/licenses/lz4.txt")
PINNED_TOOLCHAIN = re.search(r'^channel\s*=\s*"([^"]+)"', (ROOT / "src" / "launcher" /
                             "rust-toolchain.toml").read_text(encoding="utf-8"),
                             re.MULTILINE).group(1)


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
        folder = pathlib.Path(temporary.name)
        self.binary = folder / "build" / "release-windows-x64"
        self.compiler = fake_compiler(folder / "msvc")
        self.executable = self.binary / "bin" / "gauntlet.exe"

    def build(self, configured: Optional[bool] = True, tests: bool = False,
              reported: str = VERSION, caller: Optional[dict] = None):
        """Builds the Windows game in a folder of its own that counts as configured when
        `configured` says so, or when its cache says so where it is None, the game reporting
        `reported`, in a developer environment that holds `caller`'s variables. Gives the result,
        the commands run and the environments they ran in."""
        environment = {"PATH": str(self.compiler.parent), **(caller or {})}
        with contextlib.ExitStack() as stack:
            if configured is not None:
                stack.enter_context(mock.patch.object(release, "configured",
                                                      return_value=configured))
            stack.enter_context(mock.patch.object(release, "build_folder",
                                                  return_value=self.binary))
            stack.enter_context(mock.patch.object(release.devenv, "WINDOWS", True))
            stack.enter_context(mock.patch.object(release.devenv, "release_preset",
                                                  return_value="windows-ninja-release"))
            stack.enter_context(mock.patch.object(release.devenv, "environment",
                                                  return_value=environment))
            stack.enter_context(mock.patch.object(release.subprocess, "check_output",
                                                  return_value=reported + "\n"))
            run = stack.enter_context(mock.patch.object(launcher_file.devenv, "run"))
            result = launcher_file.build_game(SYSTEM, VERSION, tests)
        calls = run.call_args_list
        return result, [call.args[0] for call in calls], [call.kwargs["env"] for call in calls]

    def test_a_folder_configured_as_a_release_builds_the_game_alone(self):
        (binary, executable), commands, _ = self.build(configured=True)
        self.assertEqual(commands, [["cmake", "--build", str(self.binary), "--target", "gauntlet"]])
        self.assertEqual((binary, executable), (self.binary, self.executable))

    def test_a_folder_not_configured_so_is_configured_as_a_release_first(self):
        _, commands, _ = self.build(configured=False)
        self.assertEqual(commands[0][:5], ["cmake", "--preset", "windows-ninja-release", "--fresh",
                                           "-B"])
        self.assertIn("-DGDL_EMBED_DISC_ICON=OFF", commands[0])
        self.assertEqual(commands[1:], [["cmake", "--build", str(self.binary), "--target",
                                         "gauntlet"]])

    def test_a_folder_whose_configure_failed_is_configured_again_before_the_build(self):
        build = ["cmake", "--build", str(self.binary), "--target", "gauntlet"]
        write_release_cache(self.binary, self.compiler, build_file=False)
        _, commands, _ = self.build(configured=None)
        self.assertEqual(commands[0][:4], ["cmake", "--preset", "windows-ninja-release", "--fresh"])
        self.assertEqual(commands[1:], [build])
        write_release_cache(self.binary, self.compiler)
        _, commands, _ = self.build(configured=None)
        self.assertEqual(commands, [build])

    def test_the_game_builds_on_the_rust_toolchain_the_launcher_pins(self):
        for configured in (False, True):
            with self.subTest(configured=configured):
                _, commands, environments = self.build(configured=configured, tests=True)
                self.assertEqual(len(environments), len(commands))
                for env in environments:
                    self.assertEqual(env["RUSTUP_TOOLCHAIN"], PINNED_TOOLCHAIN)
                    self.assertEqual(env["PATH"], str(self.compiler.parent))

    def test_a_toolchain_the_caller_names_is_kept(self):
        _, _, environments = self.build(configured=False, caller={"RUSTUP_TOOLCHAIN": "nightly"})
        self.assertEqual([env["RUSTUP_TOOLCHAIN"] for env in environments], ["nightly", "nightly"])

    def test_the_unit_tests_are_built_and_run_when_asked(self):
        _, commands, _ = self.build(configured=True, tests=True)
        self.assertEqual(commands, [
            ["cmake", "--build", str(self.binary), "--target", "gauntlet", "tests"],
            ["ctest", "--test-dir", str(self.binary), "-LE", "gpu|assets|unpacked",
             "--output-on-failure"]])

    def test_a_game_of_another_version_is_refused(self):
        with self.assertRaisesRegex(ValueError, "differs from VERSION"):
            self.build(configured=True, reported="0.9.0")


class RuntimeTests(unittest.TestCase):
    """The runtime a launcher file carries, made from a tree without git, with the launcher's
    licence notices and never the old installer's."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl package runtime ")
        self.addCleanup(temporary.cleanup)
        self.folder = pathlib.Path(temporary.name)
        self.staging = self.folder / "staging"
        self.staging.mkdir()
        self.binary = self.folder / "build"
        self.executable = self.folder / "gauntlet.exe"
        self.inputs = {}
        for name, content in {"gauntlet.exe": b"game", "config.json": b"{}",
                              "zlib-copyright": b"zlib", "rust.txt": b"crates"}.items():
            self.inputs[name] = self.folder / name
            self.inputs[name].write_bytes(content)

    def make(self, cargo_about: bool):
        """Makes the runtime where cargo-about is installed or not, git refusing every question.
        Gives the runtime's names, its build record, what was printed and the data the game's
        files were chosen from."""
        game_files = [(self.inputs["gauntlet.exe"], "gauntlet.exe"),
                      (self.inputs["config.json"], "data/config.json")]
        found = "C:/tools/cargo-about.exe" if cargo_about else None
        which = shutil.which
        out = io.StringIO()
        with mock.patch.object(launcher_file, "git_output", return_value=None), \
                mock.patch.object(release, "public_game_files",
                                  return_value=game_files) as public, \
                mock.patch.object(release, "dependency_notices",
                                  return_value=[(self.inputs["zlib-copyright"],
                                                 "licenses/vcpkg/zlib.txt")]), \
                mock.patch.object(release, "networking_notices",
                                  return_value=[(self.inputs["rust.txt"],
                                                 "licenses/rust.txt")]) as networking, \
                mock.patch.object(release, "compiler_runtime_files", return_value=[]), \
                mock.patch.object(release, "licenses", side_effect=AssertionError("installer")), \
                mock.patch.object(launcher_file.shutil, "which",
                                  side_effect=lambda name, *rest, **options: found
                                  if name == "cargo-about" else which(name, *rest, **options)), \
                contextlib.redirect_stdout(out):
            runtime = launcher_file.make_runtime(self.binary, self.executable, self.staging,
                                                 VERSION, SYSTEM)
            tracked = launcher_file.tracked_data(ROOT)
        self.assertEqual(runtime, self.staging / payload.RUNTIME_SECTION)
        self.assertEqual(networking.call_count, 1 if cargo_about else 0)
        ((binary, executable, staging, chosen_from), _) = public.call_args
        self.assertEqual((binary, executable, staging), (self.binary, self.executable,
                                                         self.staging))
        self.assertEqual(chosen_from, tracked)
        with zipfile.ZipFile(runtime) as archive:
            names = set(archive.namelist())
            record = json.loads(archive.read("build-info.json"))
        return names, record, out.getvalue()

    def test_the_runtime_carries_the_launchers_notices_and_the_rust_ones_with_cargo_about(self):
        names, record, printed = self.make(cargo_about=True)
        self.assertEqual(names, {"gauntlet.exe", "data/config.json", "licenses/project.txt",
                                 "licenses/vcpkg/zlib.txt", "licenses/rust.txt", "VERSION",
                                 "portable.flag", "build-info.json"})
        self.assertEqual(printed, "")
        self.assertEqual((record["version"], record["platform"], record["executable"]),
                         (VERSION, SYSTEM, "gauntlet.exe"))

    def test_without_cargo_about_the_rust_notices_are_left_out_in_one_line(self):
        names, _, printed = self.make(cargo_about=False)
        self.assertNotIn("licenses/rust.txt", names)
        self.assertIn("licenses/project.txt", names)
        self.assertEqual(printed.splitlines(), ["cargo-about is not installed: the runtime leaves "
                                                "out the Rust crates' licence notices"])

    def test_a_tree_without_git_names_its_runtime_source_and_chooses_from_all_its_data(self):
        names, record, _ = self.make(cargo_about=False)
        self.assertEqual(record["commit"], launcher_file.SOURCE_COMMIT)
        self.assertFalse(any(name.startswith("licenses/installer") for name in names))
        self.assertNotIn("licenses/THIRD-PARTY.txt", names)
        self.assertEqual(record["files"]["VERSION"], sha256(ROOT / "VERSION"))
        self.assertEqual(record["files"]["licenses/project.txt"], sha256(ROOT / "LICENSE"))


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

    def make(self, commit: str = "abc123", check=headless_stand_in, version: str = VERSION,
             system: str = SYSTEM):
        """Makes the launcher file of a small runtime that names `commit`, the headless program's
        check answered by `check`."""
        def runtime(_binary, _executable, staging, runtime_version, system, notices=()):
            self.runtime_notices = notices
            return fake_runtime(staging, commit, runtime_version, system)
        with mock.patch.object(launcher_file, "make_runtime", side_effect=runtime), \
                mock.patch.object(launcher_file.subprocess, "run", side_effect=check):
            return launcher_file.make_launcher_file(self.folder, self.folder / "gauntlet.exe",
                                                    self.program, self.headless, self.output,
                                                    version, system)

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
        linux_runtime = self.folder / "linux.exe"
        runtime = fake_runtime(self.folder / "linux", "abc123", VERSION, LINUX)
        payload.append_sections(self.program, linux_runtime, [(payload.RUNTIME_SECTION, runtime)])
        for path, version in ((packed, "1.0.1"), (linux_runtime, VERSION)):
            with self.subTest(path=path.name, version=version), \
                    self.assertRaisesRegex(ValueError, "not of"):
                launcher_file.check_sections(path, version, SYSTEM)

    def test_a_program_carrying_other_sections_is_refused(self):
        extra = self.folder / "extra.bin"
        extra.write_bytes(b"extra")
        runtime = fake_runtime(self.folder, "abc123")
        for label, sections in (
                ("none", []),
                ("another after the runtime", [(payload.RUNTIME_SECTION, runtime),
                                               ("extra", extra)]),
                ("the window too", [(payload.WINDOW_SECTION, self.program),
                                    (payload.RUNTIME_SECTION, runtime)])):
            with self.subTest(label):
                packed = self.folder / f"packed {label}.exe"
                payload.append_sections(self.program, packed, sections)
                with self.assertRaisesRegex(ValueError, re.escape("not ['runtime.zip']")):
                    launcher_file.check_sections(packed, VERSION, SYSTEM)

    def test_windows_carries_the_runtime_alone_and_linux_the_window_then_the_runtime(self):
        self.assertEqual(launcher_file.SECTIONS, {SYSTEM: (payload.RUNTIME_SECTION,),
                                                  LINUX: ENTRY_FORM})
        self.assertIs(launcher_file.SECTIONS[LINUX], entry_file.ENTRY_SECTIONS)

    def test_the_windows_runtime_alone_is_appended_to_the_window_program(self):
        self.headless.write_bytes(TINY_ELF)
        runtime = fake_runtime(self.folder, "abc123")
        packed = self.folder / "packed.exe"
        launcher_file.assemble(SYSTEM, self.program, self.headless, runtime, packed)
        launcher_file.check_sections(packed, VERSION, SYSTEM)
        expected = self.folder / "expected.exe"
        payload.append_sections(self.program, expected, [(payload.RUNTIME_SECTION, runtime)])
        self.assertEqual(packed.read_bytes(), expected.read_bytes())

    def test_the_linux_file_is_the_headless_program_carrying_the_window_then_the_runtime(self):
        self.headless.write_bytes(TINY_ELF)
        runtime = fake_runtime(self.folder, "abc123", VERSION, LINUX)
        packed = self.folder / "packed"
        launcher_file.assemble(LINUX, self.program, self.headless, runtime, packed)
        launcher_file.check_sections(packed, VERSION, LINUX)
        entry_file.check_entry_sections(packed, VERSION, self.program, runtime)
        found = payload.read_sections(packed, verify=True)
        self.assertEqual(packed.read_bytes()[:found.program_length], TINY_ELF)
        self.assertEqual([(section.name, section.sha256) for section in found.sections],
                         [(payload.WINDOW_SECTION, sha256(self.program)),
                          (payload.RUNTIME_SECTION, sha256(runtime))])
        if os.name != "nt":
            self.assertEqual(stat.S_IMODE(os.stat(packed).st_mode), entry_file.PROGRAM_MODE)

    def test_a_linux_window_that_carries_sections_is_refused_and_nothing_is_written(self):
        self.headless.write_bytes(TINY_ELF)
        runtime = fake_runtime(self.folder, "abc123", VERSION, LINUX)
        carrier = self.folder / "carrier"
        payload.append_sections(self.headless, carrier, [(payload.RUNTIME_SECTION, runtime)])
        packed = self.folder / "packed"
        with self.assertRaises(payload.SectionsError) as caught:
            launcher_file.assemble(LINUX, carrier, self.headless, runtime, packed)
        self.assertEqual(caught.exception.rule, "carriesSections")
        self.assertFalse(packed.exists())

    def test_sections_out_of_the_linux_tables_order_or_missing_one_are_refused(self):
        self.headless.write_bytes(TINY_ELF)
        runtime = fake_runtime(self.folder, "abc123", VERSION, LINUX)
        for label, sections in (
                ("the interim form", [(payload.RUNTIME_SECTION, runtime)]),
                ("in the other order", [(payload.RUNTIME_SECTION, runtime),
                                        (payload.WINDOW_SECTION, self.program)]),
                ("without the runtime", [(payload.WINDOW_SECTION, self.program)])):
            with self.subTest(label):
                packed = self.folder / f"packed {label}"
                payload.append_sections(self.headless, packed, sections)
                with self.assertRaisesRegex(ValueError,
                                            re.escape("not ['launcher', 'runtime.zip']")):
                    launcher_file.check_sections(packed, VERSION, LINUX)

    def test_a_linux_file_carrying_a_windows_runtime_is_refused(self):
        self.headless.write_bytes(TINY_ELF)
        packed = self.folder / "packed"
        launcher_file.assemble(LINUX, self.program, self.headless,
                               fake_runtime(self.folder, "abc123"), packed)
        with self.assertRaisesRegex(ValueError, "not of"):
            launcher_file.check_sections(packed, VERSION, LINUX)

    def test_a_bundled_linux_package_audits_its_bundle_and_carries_the_bundles_notices(self):
        self.headless.write_bytes(TINY_ELF)
        self.output = self.folder / "package" / launcher_file.output_name(VERSION, LINUX)
        bundle = self.folder / "window.zip"
        bundle.write_bytes(b"bundle")
        notice = self.folder / "zlib1g.txt"
        notice.write_text("zlib notice\n", encoding="utf-8")
        sources = {"usr/lib/libz.so.1": pathlib.Path("/usr/lib/x86_64-linux-gnu/libz.so.1")}
        notices = [(notice, "licenses/launcher/linux/zlib1g.txt")]

        def runtime(_binary, _executable, staging, runtime_version, system, given=()):
            self.runtime_notices = given
            return fake_runtime(staging, "abc123", runtime_version, system)
        with mock.patch.object(launcher_file, "make_runtime", side_effect=runtime), \
                mock.patch.object(launcher_file.subprocess, "run", side_effect=headless_stand_in), \
                mock.patch.object(release.window_bundle, "require_build_system"), \
                mock.patch.object(release.window_bundle, "build_window_bundle",
                                  return_value=(bundle, sources)), \
                mock.patch.object(release.bundle_audit, "require_window_bundle") as audit, \
                mock.patch.object(release.linux_notices, "bundle_notices",
                                  return_value=notices) as gathered:
            verified = launcher_file.make_launcher_file(
                self.folder, self.folder / "gauntlet", self.program, self.headless, self.output,
                VERSION, LINUX, bundled=True)
        self.assertEqual(verified, f"Verified {VERSION} ({LINUX})")
        audit.assert_called_once_with(bundle)
        self.assertEqual(gathered.call_args[0][0], sources)
        self.assertEqual(self.runtime_notices, tuple(notices))
        found = payload.read_sections(self.output, verify=True)
        self.assertEqual([(section.name, section.sha256) for section in found.sections][:1],
                         [(payload.WINDOW_BUNDLE_SECTION, sha256(bundle))])

    def test_a_linux_package_is_the_headless_program_carrying_the_window_then_the_runtime(self):
        self.headless.write_bytes(TINY_ELF)
        self.output = self.folder / "package" / launcher_file.output_name(VERSION, LINUX)
        checked = []

        def check(command, **options):
            checked.append(pathlib.Path(command[0]).read_bytes()[:len(TINY_ELF)])
            return headless_stand_in(command, **options)
        self.assertEqual(self.make(check=check, system=LINUX), f"Verified {VERSION} ({LINUX})")
        self.assertEqual(checked, [TINY_ELF])
        found = payload.read_sections(self.output, verify=True)
        self.assertEqual(self.output.read_bytes()[:found.program_length], TINY_ELF)
        self.assertEqual([(section.name, section.sha256) for section in found.sections][:1],
                         [(payload.WINDOW_SECTION, sha256(self.program))])
        self.assertEqual(payload.runtime_build_info(self.output)["platform"], LINUX)
        self.assertTrue(launcher_file.made_here(self.output))
        self.assert_only_the_launcher_file()
        if os.name != "nt":
            self.assertEqual(stat.S_IMODE(os.stat(self.output).st_mode), entry_file.PROGRAM_MODE)

    def test_the_launcher_file_is_assembled_from_both_programs_by_the_table(self):
        with mock.patch.object(launcher_file, "assemble", wraps=launcher_file.assemble) as assemble:
            self.assertEqual(self.make(), VERIFIED)
        (system, window, headless, runtime, staged), given = assemble.call_args
        self.assertEqual((system, window, headless), (SYSTEM, self.program, self.headless))
        self.assertEqual(given, {"bundled": False})
        self.assertEqual((runtime.name, staged.name), (payload.RUNTIME_SECTION, self.output.name))
        self.assertEqual(runtime.parent, staged.parent)
        assemble.assert_called_once()

    @unittest.skipIf(os.name == "nt", "Windows keeps no permission bits but read-only")
    def test_the_launcher_file_is_as_runnable_as_its_program(self):
        os.chmod(self.program, payload.LAUNCHER_MODE)
        self.make()
        self.assertEqual(stat.S_IMODE(os.stat(self.output).st_mode), payload.LAUNCHER_MODE)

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

    def test_a_headless_program_with_a_feature_or_without_its_features_line_is_refused(self):
        for report in (f"{VERIFIED}\nFeatures: test-hooks\n", f"{VERIFIED}\n"):
            def check(command, report=report, **_):
                return subprocess.CompletedProcess(command, 0, report, "")
            with self.subTest(report=report), \
                    self.assertRaisesRegex(ValueError, "not 'Features: none'"):
                self.make(check=check)
            self.assertFalse(self.output.exists())

    def test_the_twin_is_runnable_when_it_is_run(self):
        def check(command, **options):
            self.assertTrue(os.access(command[0], os.X_OK))
            if os.name != "nt":
                self.assertEqual(stat.S_IMODE(os.stat(command[0]).st_mode), payload.LAUNCHER_MODE)
            return headless_stand_in(command, **options)
        self.assertEqual(self.make(check=check), VERIFIED)

    @unittest.skipIf(os.name == "nt" or not os.path.exists("/bin/sh"), "runs a POSIX shell script")
    def test_a_real_twin_runs_once_written(self):
        stand_in = self.folder / "stand-in"
        stand_in.write_text(f"#!/bin/sh\nprintf '%s\\n' '{VERIFIED}' 'Features: none'\n",
                            encoding="ascii")

        staging = self.folder / "staging"
        staging.mkdir()

        def copy(_program, output, _sections):
            output.write_bytes(stand_in.read_bytes())
        runtime = fake_runtime(self.folder, "abc123")
        with mock.patch.object(launcher_file.payload, "append_sections", side_effect=copy):
            reported = launcher_file.check_twin(self.headless, runtime, staging, VERIFIED)
        self.assertEqual(reported, VERIFIED)
        self.assertEqual(stat.S_IMODE(os.stat(staging / self.headless.name).st_mode),
                         payload.LAUNCHER_MODE)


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
        for argv, tests, bundled in ((["package"], False, False),
                                     (["package", "--tests"], True, False),
                                     (["package", "--bundled"], False, True)):
            with self.subTest(argv=argv), \
                    mock.patch.object(launcher, "stop_on_signals"), \
                    mock.patch.object(launcher, "package_launcher", return_value=0) as package:
                self.assertEqual(launcher.main(argv), 0)
            package.assert_called_once_with(tests, bundled)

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
                                          VERSION, SYSTEM, False)),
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
