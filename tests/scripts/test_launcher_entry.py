from __future__ import annotations

import contextlib
import errno
import fnmatch
import glob
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shlex
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from typing import Callable, Dict, List, Optional, Tuple
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import launcher

entry_file = launcher.entry_tools()
elf_imports = launcher.import_tools()
import payload

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                     .read_text(encoding="utf-8"))
ELF = bytes.fromhex(VECTORS["programs"]["elf"])
PE = bytes.fromhex(VECTORS["programs"]["pe"])
WINDOW = ELF + bytes(2 * launcher.TAMPERED_AT)
VERSION = launcher.VERSION_FILE.read_text(encoding="utf-8").strip()
IDENTIFIER = json.loads(launcher.IDENTIFIER_FILE.read_text(encoding="utf-8"))["identifier"]
TITLE = json.loads(launcher.STRINGS_FILE.read_text(encoding="utf-8"))["strings"][
    launcher.NO_DISPLAY_TITLE]
STAMP = "2026-12-17T10:00:00Z"
NOEXEC_FLAG = 8
IMAGE = "ubuntu:24.04"
ENTRY_SOURCE = ROOT / "src" / "launcher" / "headless" / "src"
LAUNCHER_VARIABLE = "GDL_LAUNCHER_BIN"
LOADER_LINE = ("/proc/self/fd/5: error while loading shared libraries: libwebkit2gtk-4.1.so.0: "
               "cannot open shared object file: No such file or directory")
CONTAINER_ANSWERS = {
    ("ubuntu", False, ("--version",)): (0, f"{VERSION}\n", ""),
    ("ubuntu", False, ("--check-payload",)): (
        0, f"Verified {VERSION} (linux-x64)\nFeatures: none\n", ""),
    ("ubuntu", False, ()): (
        1, "", f"gdl-launcher: {TITLE} Start it from a desktop session.\n"
               "gdl-launcher: rule=noDisplay\ngdl-launcher: launcher=/in/member\n"
               "gdl-launcher: dialog=none\n"),
    ("ubuntu", True, ()): (
        1, "", "gdl-launcher: WebKitGTK 4.1 is missing. Install libwebkit2gtk-4.1-0, then "
               "restart the launcher.\ngdl-launcher: rule=webkitMissing "
               f"package=libwebkit2gtk-4.1-0\ngdl-launcher: exit=127\ngdl-launcher: "
               f"loader={LOADER_LINE}\ngdl-launcher: missing=libwebkit2gtk-4.1.so.0,"
               "libjavascriptcoregtk-4.1.so.0\ngdl-launcher: dialog=none "
               "failed=kdialog:missing,zenity:missing,xmessage:missing\n"),
    ("root", True, ()): (
        1, "", "gdl-launcher: Running as root. Start it as your own user.\n"
               "gdl-launcher: rule=root\ngdl-launcher: dialog=none "
               "failed=kdialog:missing,zenity:missing,xmessage:missing\n"),
    ("root", False, ("--version",)): (0, f"{VERSION}\n", ""),
    ("ubuntu", False, ("--bogus",)): (
        2, "", "start refused: windowArgs: the window does not take --bogus\n"),
}

Events = List[Tuple[str, List[Tuple[str, str]]]]


def written(value: str) -> str:
    return value if entry_file.entry_bare(value) else json.dumps(value, ensure_ascii=False)


def rendered(name: str, fields: List[Tuple[str, str]]) -> str:
    return " ".join([STAMP, name, *(f"{key}={written(value)}" for key, value in fields)])


def runtime_zip(path: Path, version: str = VERSION, platform: str = "linux-x64") -> Path:
    with zipfile.ZipFile(path, "x") as archive:
        archive.writestr(payload.BUILD_INFO, json.dumps({"version": version,
                                                         "platform": platform}))
    return path


def program(path: Path, data: bytes) -> Path:
    path.write_bytes(data)
    return path


def dropped(name: str) -> Callable[[Events], Events]:
    return lambda events: [event for event in events if event[0] != name]


def exec_first(events: Events) -> Events:
    executed = [event for event in events if event[0] == "exec"]
    others = [event for event in events if event[0] != "exec"]
    return others[:3] + executed + others[3:]


class FakeEntry:
    def __init__(self, noexec: Optional[Path] = None, installation: bool = True,
                 changes: Optional[Dict[int, Callable[[Events], Events]]] = None,
                 build_code: int = 0) -> None:
        self.digest = hashlib.sha256(WINDOW).hexdigest()
        self.noexec = noexec
        self.installation = installation
        self.changes = changes or {}
        self.build_code = build_code
        self.calls: List[Tuple[List[str], Dict[str, str], object, object]] = []
        self.windows = 0

    def __call__(self, command, env, timeout=None, cwd=launcher.WORKSPACE) -> int:
        self.calls.append((list(command), dict(env), timeout, cwd))
        if command[0] == "cargo":
            return self.build_code
        if command[0] == "docker":
            return 0
        started = Path(command[2] if command[0] == "xvfb-run" else command[0])
        self.windows += 1
        events = [("start", [("version", VERSION), ("kernel", "6.8.0"), ("memfdNoexec", "0")]),
                  ("file", [("path", str(started)), ("sha256", self.digest)]),
                  ("route", [("automatic", "none"), ("quiet", "yes")])]
        events += self.placement(started, env)
        events = self.changes.get(self.windows, lambda found: found)(events)
        log = Path(env["XDG_STATE_HOME"], IDENTIFIER, "logs", "entry.log")
        log.parent.mkdir(parents=True, exist_ok=True)
        with open(log, "a", encoding="utf-8", newline="\n") as stream:
            for name, fields in events:
                stream.write(rendered(name, fields) + "\n")
        return 0

    def placement(self, started: Path, env: Dict[str, str]) -> Events:
        cache = Path(env["XDG_CACHE_HOME"])
        probed = ("probe", [("exit", "0"), ("ms", "41"), ("stderr", "")])
        if self.noexec is not None and self.noexec in cache.parents:
            runtime = Path(env["XDG_RUNTIME_DIR"])
            return [("skip", [("place", str(cache / IDENTIFIER / "bin")), ("why", "noexec")]),
                    ("skip", [("place", str(runtime / IDENTIFIER)), ("why", "noexec")]),
                    ("memfd", [("exec", "retried"), ("ms", "3")]), probed,
                    ("exec", [("copy", "memfd")])]
        folder = cache / IDENTIFIER / "bin"
        if (self.installation and started.name == launcher.INSTALLED_LAUNCHER
                and (started.parent / launcher.INSTALLATION_STATE).is_dir()):
            folder = Path(os.path.realpath(started.parent), launcher.INSTALLATION_STATE, "bin")
        copy = folder / self.digest
        if not copy.exists():
            placed = "copy written"
        elif copy.read_bytes() == WINDOW:
            placed = "copy reused"
        else:
            placed = "copy replaced"
        folder.mkdir(parents=True, exist_ok=True)
        copy.write_bytes(WINDOW)
        return [(placed, [("path", str(copy)), ("ms", "12")]), probed,
                ("exec", [("copy", str(copy))])]


def container_case(command: List[str]) -> Tuple[str, bool, Tuple[str, ...]]:
    image = command.index(IMAGE)
    return (command[command.index("--user") + 1], "-e" in command[:image],
            tuple(command[image + 2:]))


class FakeOutput:
    def __init__(self, answers: Optional[Dict] = None, version: str = VERSION) -> None:
        self.answers = {**CONTAINER_ANSWERS, **(answers or {})}
        self.version = version
        self.calls: List[List[str]] = []

    def __call__(self, command: List[str]) -> subprocess.CompletedProcess:
        self.calls.append(list(command))
        if command[0] == "docker":
            code, out, err = self.answers[container_case(command)]
        elif command[1:] == ["--version"]:
            code, out, err = 0, f"{self.version}\n", ""
        else:
            code, out, err = 0, f"Verified {self.version} (linux-x64)\nFeatures: none\n", ""
        return subprocess.CompletedProcess(command, code, out, err)


class CheckEntryTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.folder = self.root / "check-entry"
        self.noexec = self.root / "noexec"
        self.noexec.mkdir()
        programs = self.root / "release"
        programs.mkdir()
        program(programs / launcher.WINDOW_PACKAGE, WINDOW)
        program(programs / launcher.HEADLESS_PACKAGE, ELF)
        self.programs = programs
        self.audits: List[Tuple[Path, Path, List[Path], int]] = []
        self.imports_refused: Optional[str] = None
        self.bundled: List[tuple] = []

    def statvfs(self, path) -> SimpleNamespace:
        return SimpleNamespace(f_flag=NOEXEC_FLAG if Path(path) == self.noexec else 0)

    def checked(self, options: List[str], entry: Optional[FakeEntry] = None,
                output: Optional[FakeOutput] = None, display: Optional[str] = None
                ) -> Tuple[int, str, str, FakeEntry, FakeOutput]:
        entry = entry or FakeEntry(self.noexec)
        output = output or FakeOutput()
        out, err = io.StringIO(), io.StringIO()

        def audited(headless: Path, window: Path, others: List[Path]) -> None:
            self.audits.append((headless, window, list(others), len(getattr(entry, "calls", []))))
            if self.imports_refused is not None:
                raise elf_imports.ImportsError(self.imports_refused)
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.dict(os.environ))
            for name in launcher.DISPLAY_VARIABLES:
                os.environ.pop(name, None)
            if display is not None:
                os.environ["DISPLAY"] = display
            stack.enter_context(mock.patch.object(launcher.sys, "platform", "linux"))
            for name, value in (("ST_NOEXEC", NOEXEC_FLAG), ("statvfs", self.statvfs)):
                stack.enter_context(mock.patch.object(launcher.os, name, value, create=True))
            for name, value in (("run", entry), ("entry_output", output),
                                ("CHECK_ENTRY", self.folder), ("RELEASE_PROGRAMS", self.programs),
                                ("SHARED_MEMORY", self.root / "shm"),
                                ("stop_on_signals", lambda: None),
                                ("entry_pass_bundled", lambda *given: self.bundled.append(given)),
                                ("environment", lambda: {"PATH": "", "TAURI_CONFIG": "{}"})):
                stack.enter_context(mock.patch.object(launcher, name, value))
            stack.enter_context(mock.patch.object(elf_imports, "require_linux_imports", audited))
            stack.enter_context(mock.patch.object(launcher.shutil, "which",
                                                  lambda name, **_: f"/usr/bin/{name}"))
            stack.enter_context(contextlib.redirect_stdout(out))
            stack.enter_context(contextlib.redirect_stderr(err))
            code = launcher.main(["check-entry", *options])
        return code, out.getvalue(), err.getvalue(), entry, output

    def member(self) -> Path:
        return self.folder / f"GauntletDarkLegacy-{VERSION}-linux-x64-launcher"

    def test_check_entry_runs_on_linux_alone(self):
        err = io.StringIO()
        with mock.patch.object(launcher.sys, "platform", "win32"), \
                mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher, "run") as run, contextlib.redirect_stderr(err):
            self.assertEqual(launcher.main(["check-entry"]), 2)
        run.assert_not_called()
        self.assertEqual(err.getvalue(), "check-entry runs on Linux\n")

    def test_the_options_reach_the_check(self):
        with mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher, "check_entry", return_value=0) as check:
            self.assertEqual(launcher.main(["check-entry", "--noexec", "n", "--container", IMAGE]),
                             0)
            launcher.main(["check-entry"])
        self.assertEqual(check.call_args_list, [mock.call("n", IMAGE), mock.call(None, None)])

    def test_the_plan_builds_the_programs_then_runs_every_pass(self):
        code, out, err, entry, output = self.checked(
            ["--noexec", str(self.noexec), "--container", IMAGE])
        self.assertEqual((code, err), (0, ""))
        self.assertTrue(out.endswith("check-entry: passed\n"), out)
        member = self.member()
        installed = self.folder / "install" / launcher.INSTALLED_LAUNCHER
        reports = self.folder / "reports"
        window = ["--check-window", "--diagnostic-log"]
        self.assertEqual([call[0] for call in entry.calls], [
            ["cargo", "build", "--locked", "--package", "gdl-launcher", "--release"],
            ["cargo", "build", "--locked", "--package", "gdl-launcher-headless", "--release"],
            ["xvfb-run", "-a", str(member), *window, str(reports / "a1.log")],
            ["xvfb-run", "-a", str(member), *window, str(reports / "a2.log")],
            ["xvfb-run", "-a", str(member), *window, str(reports / "a3.log")],
            ["xvfb-run", "-a", str(installed), *window, str(reports / "a4.log")],
            ["xvfb-run", "-a", str(member), *window, str(reports / "b.log")],
            ["docker", "pull", IMAGE],
        ])
        self.assertEqual(self.audits, [(self.programs / launcher.HEADLESS_PACKAGE,
                                        self.programs / launcher.WINDOW_PACKAGE, [], 2)])
        self.assertEqual(self.bundled, [(self.programs / launcher.HEADLESS_PACKAGE,
                                         self.programs / launcher.WINDOW_PACKAGE,
                                         self.folder / "runtime.zip", member.name,
                                         "io.github.sabishii-bit.gdl-launcher", VERSION)])
        for command, env, _, _ in entry.calls[:2]:
            self.assertEqual(env, {"PATH": ""})
        homes = self.folder / "xdg a"
        for _, env, timeout, cwd in entry.calls[2:6]:
            self.assertEqual((timeout, cwd), (launcher.ENTRY_RUN_TIMEOUT, self.folder))
            for variable, name in launcher.XDG_HOMES.items():
                self.assertEqual(env[variable], str(homes / name))
        _, env, _, _ = entry.calls[6]
        self.assertEqual(Path(env["XDG_CACHE_HOME"]).name, "cache")
        self.assertEqual(Path(env["XDG_RUNTIME_DIR"]).name, "run")
        for variable in ("XDG_CACHE_HOME", "XDG_RUNTIME_DIR"):
            self.assertEqual(Path(env[variable]).parent.parent, self.noexec)
        self.assertEqual(env["XDG_STATE_HOME"], str(self.folder / "xdg-b" / "state"))
        self.assertEqual(list(self.noexec.iterdir()), [])
        self.assertEqual(output.calls[:3], [[str(member), "--version"],
                                            [str(member), "--check-payload"],
                                            [str(installed), "--version"]])
        self.assertEqual(sorted(container_case(command) for command in output.calls[3:]),
                         sorted(CONTAINER_ANSWERS))
        found = payload.read_sections(member)
        self.assertEqual([section.name for section in found.sections], ["launcher", "runtime.zip"])
        record = payload.runtime_build_info(member)
        self.assertEqual((record["version"], record["platform"], record["executable"],
                          record["commit"]), (VERSION, "linux-x64", "gauntlet", "check-entry"))
        self.assertEqual(sorted(record["files"]), [
            "VERSION", "data/config.json", "data/text/en.json", "gauntlet", "portable.flag",
            "shaders/test.spv"])

    def test_the_container_cases_start_no_shell(self):
        code, _, _, _, output = self.checked(["--container", IMAGE])
        self.assertEqual(code, 0)
        docker = [command for command in output.calls if command[0] == "docker"]
        self.assertEqual(len(docker), len(CONTAINER_ANSWERS))
        for command in docker:
            self.assertEqual(command[:7], ["docker", "run", "--rm", "--init", "--network", "none",
                                           "-v"])
            self.assertEqual(command[7], f"{self.folder}:/in:ro")
            self.assertFalse({"sh", "bash", "-c"} & set(command), command)
            self.assertEqual(command[command.index(IMAGE) + 1], f"/in/{self.member().name}")
        case = launcher.docker_case(PurePosixPath("/c"), "m", IMAGE, "ubuntu", True, ["--x"])
        self.assertEqual(case, ["docker", "run", "--rm", "--init", "--network", "none", "-v",
                                "/c:/in:ro", "--user", "ubuntu", "-e", "DISPLAY=:99", IMAGE,
                                "/in/m", "--x"])

    def test_a_display_runs_the_window_without_xvfb(self):
        code, _, _, entry, _ = self.checked([], display=":1")
        self.assertEqual(code, 0)
        windows = [call[0] for call in entry.calls if call[0][0] != "cargo"]
        self.assertEqual(len(windows), 4)
        for command in windows:
            self.assertNotIn("xvfb-run", command)
            self.assertEqual(command[1:3], ["--check-window", "--diagnostic-log"])

    def test_without_a_noexec_folder_pass_b_is_skipped_and_without_a_container_pass_c(self):
        code, out, _, entry, output = self.checked([])
        self.assertEqual(code, 0)
        self.assertIn("pass B skipped: no noexec folder\n", out)
        self.assertEqual(entry.windows, 4)
        self.assertFalse([command for command in output.calls if command[0] == "docker"])

    def test_a_noexec_shared_memory_folder_takes_pass_b(self):
        self.noexec = self.root / "shm"
        self.noexec.mkdir()
        code, out, _, entry, _ = self.checked([], entry=FakeEntry(self.root / "shm"))
        self.assertEqual(code, 0)
        self.assertNotIn("pass B skipped", out)
        self.assertEqual(entry.windows, 5)
        self.assertEqual(Path(entry.calls[-1][1]["XDG_CACHE_HOME"]).parent.parent, self.noexec)

    def test_a_noexec_option_naming_another_folder_is_refused_before_any_build(self):
        other = self.root / "other"
        other.mkdir()
        for folder in (other, self.root / "missing"):
            code, _, err, entry, _ = self.checked(["--noexec", str(folder)])
            self.assertEqual(code, 2)
            self.assertIn("is not a folder mounted noexec", err)
            self.assertEqual(entry.calls, [])

    def test_a_failed_build_runs_no_pass(self):
        code, _, _, entry, output = self.checked([], entry=FakeEntry(build_code=101))
        self.assertEqual(code, 101)
        self.assertEqual(len(entry.calls), 1)
        self.assertEqual(output.calls, [])
        self.assertFalse(self.folder.exists())
        self.assertEqual(self.audits, [])

    def test_a_program_beyond_its_measured_libraries_fails_before_any_pass(self):
        self.imports_refused = (f"{self.programs / launcher.WINDOW_PACKAGE} needs libnotify.so.4, "
                                "beyond its measured libraries")
        code, out, err, entry, output = self.checked(["--noexec", str(self.noexec),
                                                      "--container", IMAGE])
        self.assertEqual(code, 1)
        self.assertEqual(err, f"check-entry: failed: {self.imports_refused}\n")
        self.assertNotIn("check-entry: passed", out)
        self.assertEqual([call[0][0] for call in entry.calls], ["cargo", "cargo"])
        self.assertEqual((entry.windows, output.calls), (0, []))
        self.assertFalse(self.folder.exists())

    def test_each_window_run_fails_on_a_missing_or_reordered_event(self):
        runs = {1: "a1.log", 2: "a2.log", 3: "a3.log", 4: "a4.log", 5: "b.log"}
        for number, report in runs.items():
            for change in (dropped("probe"), exec_first):
                with self.subTest(run=number, change=change):
                    entry = FakeEntry(self.noexec, changes={number: change})
                    code, out, err, entry, _ = self.checked(
                        ["--noexec", str(self.noexec)], entry=entry)
                    self.assertEqual(code, 1)
                    self.assertEqual(entry.windows, number)
                    self.assertIn("check-entry: failed: ", err)
                    self.assertIn(report, err)
                    self.assertIn("entry.log:", err)
                    self.assertNotIn("check-entry: passed", out)

    def test_each_pass_b_skip_is_needed_in_its_place(self):
        swapped = (lambda events: [events[0], events[1], events[2], events[4], events[3],
                                   *events[5:]])
        for change in (dropped("skip"), dropped("memfd"), swapped):
            with self.subTest(change=change):
                code, _, err, _, _ = self.checked(["--noexec", str(self.noexec)],
                                                  entry=FakeEntry(self.noexec,
                                                                  changes={5: change}))
                self.assertEqual(code, 1)
                self.assertIn("b.log", err)

    def test_the_installation_run_expects_the_installations_copy_not_the_caches(self):
        code, _, err, entry, _ = self.checked([], entry=FakeEntry(installation=False))
        self.assertEqual(code, 1)
        self.assertEqual(entry.windows, 4)
        expected = Path(os.path.realpath(self.folder / "install"), ".gdl-launcher", "bin",
                        entry.digest)
        self.assertIn(repr(str(expected)), err)

    def test_a_copy_that_does_not_hold_the_window_fails(self):
        def spoiled(events: Events) -> Events:
            copy = Path(next(value for key, value in events[3][1] if key == "path"))
            copy.write_bytes(b"spoiled")
            return events
        for number in (2, 4):
            with self.subTest(run=number):
                code, _, err, entry, _ = self.checked([],
                                                      entry=FakeEntry(changes={number: spoiled}))
                self.assertEqual(code, 1)
                self.assertEqual(entry.windows, number)
                self.assertIn("does not hold the release window", err)
                self.assertIn("entry.log:", err)
                self.assertIn(f"a{number}.log", err)

    def test_a_copy_too_short_to_tamper_with_names_the_runs_files(self):
        copy = program(self.root / "short", ELF)
        files = (self.root / "entry.log", self.root / "a2.log")
        with self.assertRaises(launcher.EntryCheckFailure) as refused:
            launcher.tamper(copy, files)
        self.assertEqual(refused.exception.files, files)
        self.assertIn(f"ends before byte {launcher.TAMPERED_AT}", str(refused.exception))
        self.assertEqual(copy.read_bytes(), ELF)

    def test_pass_zero_fails_on_another_version(self):
        code, _, err, entry, _ = self.checked([], output=FakeOutput(version="9.9.9"))
        self.assertEqual(code, 1)
        self.assertEqual(entry.windows, 0)
        self.assertIn("--version exited 0", err)

    def test_a_container_case_that_answers_otherwise_fails(self):
        webkit = ("ubuntu", True, ())
        code, out, err = CONTAINER_ANSWERS[webkit]
        cases = [
            (webkit, (1, "", "gdl-launcher: rule=webkitMissing\n"
                             "gdl-launcher: missing=libwebkit2gtk-4.1.so.0\n"
                             "gdl-launcher: dialog=none\n")),
            (webkit, (code, out, err.replace("dialog=none", "dialog=zenity"))),
            (webkit, (code, out, err.replace("missing=libwebkit2gtk-4.1.so.0,", "missing="))),
            (("root", True, ()), (1, "", "gdl-launcher: rule=root package=x\n"
                                         "gdl-launcher: dialog=none\n")),
            (("ubuntu", False, ()), (1, "", "gdl-launcher: rule=noDisplay\n"
                                            "gdl-launcher: dialog=none\n")),
            (("ubuntu", False, ("--bogus",)), (2, "", "gdl-launcher: rule=windowArgs\n")),
            (("ubuntu", False, ("--bogus",)), (
                2, "", "start refused: windowArgs: the window does not take --bogus\n"
                       "gdl-launcher: rule=windowArgs\n")),
            (("ubuntu", False, ("--check-payload",)), (
                0, "Verified 9.9.9 (linux-x64)\nFeatures: none\n", "")),
            (("ubuntu", False, ("--version",)), (0, "9.9.9\n", "")),
            (("root", False, ("--version",)), (1, "", "")),
        ]
        for case, answer in cases:
            with self.subTest(case=case):
                code, _, err, _, _ = self.checked(["--container", IMAGE],
                                                  output=FakeOutput({case: answer}))
                self.assertEqual(code, 1)
                self.assertIn("check-entry: failed: docker run", err)

    def test_a_pull_is_retried_once(self):
        pulls = []

        def pulled(command, env, timeout=None, cwd=launcher.WORKSPACE):
            if command[0] != "docker":
                return entry(command, env, timeout, cwd)
            pulls.append(command)
            return 1
        entry = FakeEntry()
        code, _, err, _, output = self.checked(["--container", IMAGE], entry=pulled)
        self.assertEqual(code, 1)
        self.assertEqual(pulls, [["docker", "pull", IMAGE]] * 2)
        self.assertIn("failed twice", err)
        self.assertFalse([command for command in output.calls if command[0] == "docker"])

    def test_the_folder_stays_after_a_run_and_is_renewed_at_the_next(self):
        code, _, _, entry, _ = self.checked([])
        self.assertEqual(code, 0)
        installation = self.folder / "install"
        kept = [self.member(), installation / launcher.INSTALLED_LAUNCHER,
                self.folder / payload.RUNTIME_SECTION,
                self.folder / "xdg a" / "cache" / IDENTIFIER / "bin" / entry.digest,
                installation / launcher.INSTALLATION_STATE / "bin" / entry.digest,
                self.folder / "xdg a" / "state" / IDENTIFIER / "logs" / "entry.log"]
        for path in kept:
            self.assertTrue(path.is_file(), path)
        stray = program(self.folder / "stray", b"")
        code, _, err, entry, _ = self.checked([])
        self.assertEqual((code, err), (0, ""))
        self.assertEqual(entry.windows, 4)
        self.assertFalse(stray.exists())

    def test_a_just_written_program_is_started_again_while_its_text_is_busy(self):
        busy = OSError(errno.ETXTBSY, "Text file busy")
        start = mock.Mock(side_effect=[busy, busy, "started"])
        with mock.patch.object(launcher.time, "sleep") as sleep:
            self.assertEqual(launcher.text_busy_retried(start), "started")
        self.assertEqual((start.call_count, sleep.call_count), (3, 2))
        refused = mock.Mock(side_effect=OSError(errno.EACCES, "Permission denied"))
        with self.assertRaises(PermissionError):
            launcher.text_busy_retried(refused)
        self.assertEqual(refused.call_count, 1)
        late = mock.Mock(side_effect=busy)
        with mock.patch.object(launcher.time, "monotonic", side_effect=[0.0, 5.0]), \
                self.assertRaises(OSError):
            launcher.text_busy_retried(late)
        self.assertEqual(late.call_count, 1)


class EntryFileTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.headless = program(self.folder / "headless", ELF)
        self.window = program(self.folder / "window", WINDOW)
        self.runtime = runtime_zip(self.folder / "runtime.zip")

    def test_the_window_comes_before_the_runtime_in_a_runnable_file(self):
        output = self.folder / "entry"
        with mock.patch.object(entry_file.os, "chmod", wraps=os.chmod) as chmod:
            entry_file.assemble_entry_file(self.headless, self.window, self.runtime, output)
        self.assertEqual(chmod.call_args, mock.call(output, 0o755))
        if os.name == "posix":
            self.assertEqual(stat.S_IMODE(output.stat().st_mode), 0o755)
        found = payload.read_sections(output)
        self.assertEqual([section.name for section in found.sections],
                         ["launcher", "runtime.zip"])
        self.assertEqual(found.program_length, len(ELF))
        self.assertEqual([section.sha256 for section in found.sections],
                         [entry_file.file_digest(self.window),
                          entry_file.file_digest(self.runtime)])
        entry_file.check_entry_sections(output, VERSION, self.window, self.runtime)

    def test_a_window_that_carries_sections_is_refused(self):
        for name, host in (("elf", ELF), ("pe", PE)):
            with self.subTest(program=name):
                carrier = self.folder / f"carrier-{name}"
                payload.append_sections(program(self.folder / f"host-{name}", host), carrier,
                                        [(payload.RUNTIME_SECTION, self.runtime)])
                output = self.folder / f"entry-{name}"
                with self.assertRaises(payload.SectionsError) as refused:
                    entry_file.assemble_entry_file(self.headless, carrier, self.runtime, output)
                self.assertEqual(refused.exception.rule, "carriesSections")
                self.assertFalse(output.exists())
                window = program(self.folder / f"window-{name}", host)
                entry_file.assemble_entry_file(self.headless, window, self.runtime, output)
                entry_file.check_entry_sections(output, VERSION, window, self.runtime)

    def test_the_sections_check_refuses_every_other_file(self):
        def appended(name: str, sections) -> Path:
            output = self.folder / name
            payload.append_sections(self.headless, output, sections)
            return output
        window = (payload.WINDOW_SECTION, self.window)
        runtime = (payload.RUNTIME_SECTION, self.runtime)
        changed = program(self.folder / "changed", WINDOW + b"\x01")
        other = runtime_zip(self.folder / "other.zip", version="9.9.9")
        windows = runtime_zip(self.folder / "windows.zip", platform="windows-x64")
        cases = [
            (appended("reordered", [runtime, window]), self.window, self.runtime, "sections"),
            (appended("alone", [runtime]), self.window, self.runtime, "sections"),
            (appended("entry", [window, runtime]), changed, self.runtime, "does not hold"),
            (appended("older", [window, (payload.RUNTIME_SECTION, other)]), self.window, other,
             "runtime of 9.9.9"),
            (appended("system", [window, (payload.RUNTIME_SECTION, windows)]), self.window,
             windows, "for windows-x64"),
        ]
        for path, window_file, runtime_file, message in cases:
            with self.subTest(path=path.name):
                with self.assertRaisesRegex(ValueError, message):
                    entry_file.check_entry_sections(path, VERSION, window_file, runtime_file)


class EntryLogTests(unittest.TestCase):
    def test_bare_values_read_back(self):
        for line, name, fields in [
            (f"{STAMP} copy written path=/home/player/.cache/id/bin/5bf8ea6d ms=56",
             "copy written", [("path", "/home/player/.cache/id/bin/5bf8ea6d"), ("ms", "56")]),
            (f"{STAMP} start kernel=5.15.167.4-microsoft-standard-WSL2 who=\u00e4", "start",
             [("kernel", "5.15.167.4-microsoft-standard-WSL2"), ("who", "\u00e4")]),
            (f"{STAMP} automatic plays", "automatic plays", []),
            (f"{STAMP} probe exit=127 ms=2", "probe", [("exit", "127"), ("ms", "2")]),
        ]:
            with self.subTest(line=line):
                self.assertEqual(entry_file.entry_line(line), (STAMP, name, fields))

    def test_json_string_values_read_back(self):
        for value, text in [
            ("/home/player/Games/Gauntlet Dark Legacy/.gdl-launcher/bin",
             '"/home/player/Games/Gauntlet Dark Legacy/.gdl-launcher/bin"'),
            ("k=v", '"k=v"'),
            ('say "hi"', '"say \\"hi\\""'),
            ("a\\b", '"a\\\\b"'),
            ("one\ntwo", '"one\\ntwo"'),
            ("one\ttwo", '"one\\ttwo"'),
            ("carriage\r", '"carriage\\u000d"'),
            ("nul\x00", '"nul\\u0000"'),
            ("delete\x7f", '"delete\\u007f"'),
            ("next\x85line", '"next\\u0085line"'),
            ("Spieler \u00e4 \u00f6", '"Spieler \u00e4 \u00f6"'),
            ("no\xa0break", '"no\xa0break"'),
            ("", '""'),
        ]:
            with self.subTest(value=value):
                self.assertEqual(entry_file.entry_line(f"{STAMP} file path={text} size=9525122"),
                                 (STAMP, "file", [("path", value), ("size", "9525122")]))
                self.assertFalse(entry_file.entry_bare(value))

    def test_an_unreadable_launcher_file_is_its_own_event(self):
        launcher_path = "/home/player/Games/Gauntlet Dark Legacy/GauntletDarkLegacy-Launcher"
        self.assertEqual(
            entry_file.entry_line(f'{STAMP} file unreadable path="{launcher_path}" '
                                  "error=\"the section table's hash does not match\""),
            (STAMP, "file unreadable", [("path", launcher_path),
                                        ("error", "the section table's hash does not match")]))
        self.assertEqual(
            entry_file.entry_line(f"{STAMP} file unreadable path=/opt/gdl/launcher error=EIO"),
            (STAMP, "file unreadable", [("path", "/opt/gdl/launcher"), ("error", "EIO")]))
        self.assertIsNone(entry_file.entry_line(
            f"{STAMP} file path=/opt/gdl/launcher unreadable error=EIO"))

    def test_lossy_and_long_values_read_back(self):
        self.assertEqual(entry_file.entry_line(f'{STAMP} skip place="/home/player/\ufffd copy" '
                                               "why=link"),
                         (STAMP, "skip", [("place", "/home/player/\ufffd copy"),
                                          ("why", "link")]))
        long = "x" * 1000
        self.assertEqual(entry_file.entry_line(f"{STAMP} panic first={long} second={long}"),
                         (STAMP, "panic", [("first", long), ("second", long)]))

    def test_escapes_read_as_json_reads_them(self):
        self.assertEqual(
            entry_file.entry_line(f'{STAMP} exec failed error="Permission denied (os error 13)" '
                                  "copy=memfd"),
            (STAMP, "exec failed", [("error", "Permission denied (os error 13)"),
                                    ("copy", "memfd")]))
        self.assertEqual(entry_file.entry_line('s probe stderr="\\u0041\\/\\b\\f\\r" k=v'),
                         ("s", "probe", [("stderr", "A/\b\f\r"), ("k", "v")]))

    def test_what_the_entry_never_writes_is_refused(self):
        for line in [
            "", STAMP, f"{STAMP} ", f"{STAMP} copy=written", f'{STAMP} copy path="/home/player',
            f'{STAMP} copy path="/home/player\\"', f"{STAMP} copy path=",
            f'{STAMP} copy path=a"b', f"{STAMP} copy path=a\\b", f'{STAMP} copy path="a"b',
            f'{STAMP} copy path="a\\x"', f'{STAMP} copy path="a\nb"', f"{STAMP} copy path=a\tb",
            f"{STAMP} copy path=a ms=1 written", f"{STAMP} copy 1path=a",
            f"{STAMP} copy pa-th=a", f"{STAMP} copy  path=a", f"{STAMP} copy path=a ",
            f"{STAMP}  copy", f'{STAMP} copy"x path=a', "stamp=1 copy",
            f'{STAMP} copy path="\\ud800"',
        ]:
            with self.subTest(line=line):
                self.assertIsNone(entry_file.entry_line(line))

    def test_the_events_are_read_line_by_line_from_the_vocabulary(self):
        path = "/home/player/Games/Gauntlet Dark Legacy/.gdl-launcher/bin/ab\u2028cd"
        text = (f"{STAMP} route automatic=none quiet=yes\n"
                f"{STAMP} copy written path={json.dumps(path, ensure_ascii=False)} ms=5\n")
        self.assertEqual(entry_file.entry_events(text), [
            ("route", {"automatic": "none", "quiet": "yes"}),
            ("copy written", {"path": path, "ms": "5"})])
        self.assertEqual(entry_file.entry_events(""), [])
        for broken in (f"{STAMP} copy taken path=/a\n", f"{STAMP} route\n\n",
                       f"{STAMP} route quiet=\"yes\n"):
            with self.subTest(text=broken), self.assertRaises(ValueError):
                entry_file.entry_events(broken)

    def test_the_vocabulary_is_the_entry_programs(self):
        source = (ENTRY_SOURCE / "entry.rs").read_text(encoding="utf-8")
        block = source[source.index("const START: &str"):source.index("trait EntrySystem")]
        names = set(re.findall(r'const [A-Z_]+: &str = "([^"]+)";', block))
        native = (ENTRY_SOURCE / "entry_native.rs").read_text(encoding="utf-8")
        names.update(re.findall(r'const PANIC_EVENT: &str = "([^"]+)";', native))
        self.assertEqual(names, set(entry_file.ENTRY_EVENTS))

    def test_wanted_events_are_found_in_their_order(self):
        events = [("skip", {"why": "noexec"}), ("memfd", {"exec": "flag"}),
                  ("probe", {"exit": "0"}), ("exec", {"copy": "memfd"})]
        wanted = [("memfd", {"exec": ("flag", "retried")}), ("exec", {"copy": "memfd"})]
        self.assertIsNone(entry_file.unmatched_event(events, wanted))
        for missing in ([("probe", {"exit": "1"})], [("exec", {}), ("probe", {})],
                        [("memfd", {"exec": "retried"})], [("trace", {})],
                        [("skip", {}), ("skip", {})]):
            with self.subTest(wanted=missing):
                self.assertIn(repr(missing[-1][0]), entry_file.unmatched_event(events, missing))


@unittest.skipUnless(sys.platform.startswith("linux"), "the entry form is the Linux launcher's")
class BuiltEntryTests(unittest.TestCase):
    def test_a_built_headless_program_reads_the_entry_file_it_carries(self):
        if LAUNCHER_VARIABLE not in os.environ:
            self.skipTest(f"{LAUNCHER_VARIABLE} names no built launcher")
        headless = ROOT / os.environ[LAUNCHER_VARIABLE]
        self.assertTrue(headless.is_file(), headless)
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            window = program(folder / "window", WINDOW)
            runtime = launcher.entry_runtime(folder, headless, VERSION)
            member = folder / launcher.entry_member(VERSION)
            entry_file.assemble_entry_file(headless, window, runtime, member)
            entry_file.check_entry_sections(member, VERSION, window, runtime)
            launcher.entry_pass_zero(member, VERSION)


WORKFLOWS = ROOT / ".github" / "workflows"
LAUNCHER_JOB = "launcher"
LINUX_ONLY = "runner.os == 'Linux'"
HEADLESS_STEP = "The headless program, optimised"
WINDOW_STEP = "The window program, optimised"
MOUNT_STEP = "A folder where no program may run"
ENTRY_STEP = "The entry program, its window copy, its memfd and a bare system"
LOGS_STEP = "Retain the entry program's logs"
ENTRY_STEPS = (WINDOW_STEP, MOUNT_STEP, ENTRY_STEP, LOGS_STEP)
ENTRY_ARTIFACT = "entry-check-${{ runner.os }}"
RUNNER_SYSTEMS = ("Linux", "Windows")
RELEASE_ARTIFACTS = ("installer-*", "launcher-*")
UPLOAD = "actions/upload-artifact@"
DOWNLOAD = "actions/download-artifact@"
LAUNCHER_SCRIPT = ["python", "scripts/launcher.py"]
ENTRY_WORDS = ("check-entry", "noexec", "entry-check")
WINDOW_BUILD = re.compile(r"--package\s+gdl-launcher(?![\w-])")

Node = Dict[str, object]


def indentation(line: str) -> int:
    return len(line) - len(line.lstrip(" "))


def yaml_blocks(lines: List[str]) -> List[Tuple[str, List[str]]]:
    depth = indentation(lines[0])
    blocks: List[Tuple[str, List[str]]] = []
    for line in lines:
        if indentation(line) == depth:
            blocks.append((line.strip(), []))
        else:
            blocks[-1][1].append(line)
    return blocks


def yaml_value(value: str, body: List[str]) -> object:
    if value == "|":
        return "\n".join(line.strip() for line in body)
    if value or not body:
        return value
    if body[0].lstrip().startswith("- "):
        return [yaml_mapping([" " * (indentation(body[0]) + 2) + head[2:], *lines])
                for head, lines in yaml_blocks(body)]
    return yaml_mapping(body)


def yaml_mapping(lines: List[str]) -> Node:
    found: Node = {}
    for head, body in yaml_blocks(lines):
        key, _, value = head.partition(":")
        found[key] = yaml_value(value.strip(), body)
    return found


def workflow_jobs(name: str) -> Dict[str, Node]:
    text = (WORKFLOWS / name).read_text(encoding="utf-8")
    lines = [line for line in text.splitlines()
             if line.strip() and not line.lstrip().startswith("#")]
    return yaml_mapping(lines)["jobs"]


def release_downloads() -> List[Node]:
    return [step for job in workflow_jobs("release.yml").values()
            for step in job.get("steps", []) if str(step.get("uses", "")).startswith(DOWNLOAD)]


def launched(argv: List[str]) -> Tuple[int, List[List[str]]]:
    commands: List[List[str]] = []

    def recorded(command, env, timeout=None, cwd=None) -> int:
        commands.append(list(command))
        return 0

    with mock.patch.object(launcher, "stop_on_signals"), \
            mock.patch.object(launcher, "environment", return_value={}), \
            mock.patch.object(launcher, "run", recorded):
        code = launcher.main(argv)
    return code, commands


class EntryWorkflowTests(unittest.TestCase):
    def setUp(self) -> None:
        self.jobs = workflow_jobs("ci.yml")
        self.steps = self.jobs[LAUNCHER_JOB]["steps"]
        self.named = {step.get("name"): step for step in self.steps}

    def script(self, name: str) -> List[str]:
        argv = shlex.split(self.named[name]["run"])
        self.assertEqual(argv[:2], LAUNCHER_SCRIPT)
        return argv[2:]

    def test_the_reader_takes_mappings_sequences_and_block_text(self):
        found = yaml_mapping(["a:", "  b: c:d", "  s:", "    - n: one", "      run: |",
                              "        x", "        y", "    - uses: u", "      with:",
                              "        k: v"])
        self.assertEqual(found, {"a": {"b": "c:d", "s": [{"n": "one", "run": "x\ny"},
                                                         {"uses": "u", "with": {"k": "v"}}]}})

    def test_the_entry_steps_follow_the_optimised_headless_program_in_order(self):
        names = [step.get("name") for step in self.steps]
        start = names.index(HEADLESS_STEP) + 1
        self.assertEqual(names[start:start + len(ENTRY_STEPS)], list(ENTRY_STEPS))
        self.assertEqual([names.count(name) for name in (HEADLESS_STEP, *ENTRY_STEPS)],
                         [1] * (1 + len(ENTRY_STEPS)))

    def test_the_entry_steps_run_on_linux_alone(self):
        self.assertEqual({name: self.named[name]["if"] for name in ENTRY_STEPS}, {
            WINDOW_STEP: LINUX_ONLY, MOUNT_STEP: LINUX_ONLY, ENTRY_STEP: LINUX_ONLY,
            LOGS_STEP: f"always() && {LINUX_ONLY}"})
        self.assertIn("ubuntu-24.04", self.jobs[LAUNCHER_JOB]["strategy"]["matrix"]["os"])

    def test_the_launcher_job_keeps_its_timeout(self):
        self.assertEqual(self.jobs[LAUNCHER_JOB]["timeout-minutes"], "60")

    def test_the_optimised_steps_build_the_programs_check_entry_starts_from(self):
        built = [launched(self.script(name)) for name in (HEADLESS_STEP, WINDOW_STEP)]
        self.assertEqual(built, [
            (0, [["cargo", "build", "--locked", "--package", "gdl-launcher-headless",
                  "--release"]]),
            (0, [["cargo", "build", "--locked", "--package", "gdl-launcher", "--release"]])])

    def test_check_entry_takes_the_mounted_noexec_folder_and_the_bare_image(self):
        made, mounted = (shlex.split(line) for line in self.named[MOUNT_STEP]["run"].splitlines())
        self.assertEqual(made[:2], ["mkdir", "-p"])
        self.assertEqual(mounted[:4], ["sudo", "mount", "-t", "tmpfs"])
        options = mounted[mounted.index("-o") + 1].split(",")
        for option in ("noexec", "nosuid", "nodev", "mode=0700", "uid=$(id -u)", "gid=$(id -g)"):
            self.assertIn(option, options)
        folder = mounted[-1]
        self.assertEqual(made[2:], [folder])
        with mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher, "check_entry", return_value=0) as check:
            self.assertEqual(launcher.main(self.script(ENTRY_STEP)), 0)
        check.assert_called_once_with(folder, IMAGE)

    def test_the_logs_artifact_keeps_the_reports_and_both_entry_logs(self):
        step = self.named[LOGS_STEP]
        self.assertTrue(step["uses"].startswith(UPLOAD))
        settings = step["with"]
        self.assertEqual((settings["name"], settings["if-no-files-found"]),
                         (ENTRY_ARTIFACT, "warn"))
        folder = launcher.CHECK_ENTRY.relative_to(ROOT).as_posix()
        patterns = settings["path"].splitlines()
        self.assertTrue(patterns)
        for pattern in patterns:
            self.assertTrue(pattern.startswith(f"{folder}/"), pattern)
        state = launcher.XDG_HOMES[launcher.XDG_STATE_HOME]
        with tempfile.TemporaryDirectory() as name:
            top = Path(name)
            kept = [top.joinpath(folder, "reports", f"a1{launcher.LOG_SUFFIX}"),
                    top.joinpath(folder, "xdg a", state, IDENTIFIER, *launcher.ENTRY_LOG),
                    top.joinpath(folder, "xdg-b", state, IDENTIFIER, *launcher.ENTRY_LOG)]
            for path in kept:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"")
            found = {Path(match) for pattern in patterns
                     for match in glob.glob(os.path.join(name, pattern), recursive=True)}
        for path in kept:
            with self.subTest(kept=path.relative_to(top).as_posix()):
                self.assertIn(path, found)

    def test_no_other_job_runs_the_entry_checks(self):
        others = {name: job for name, job in self.jobs.items() if name != LAUNCHER_JOB}
        self.assertTrue(others)
        for name, job in others.items():
            with self.subTest(job=name):
                self.assertTrue(job["steps"])
                text = repr(job)
                for word in ENTRY_WORDS:
                    self.assertNotIn(word, text)
                self.assertIsNone(WINDOW_BUILD.search(text))

    def test_the_entry_artifact_is_apart_from_every_release_download(self):
        patterns = [*RELEASE_ARTIFACTS]
        for step in release_downloads():
            settings = step.get("with") or {}
            patterns += [settings[key] for key in ("pattern", "name") if key in settings]
        for system in RUNNER_SYSTEMS:
            artifact = ENTRY_ARTIFACT.replace("${{ runner.os }}", system)
            for pattern in patterns:
                with self.subTest(artifact=artifact, pattern=pattern):
                    self.assertFalse(fnmatch.fnmatchcase(artifact, pattern))

    def test_release_downloads_read_their_own_runs_artifacts_alone(self):
        downloads = release_downloads()
        self.assertTrue(downloads)
        for step in downloads:
            settings = step.get("with") or {}
            with self.subTest(step=settings):
                self.assertNotIn("run-id", settings)
                self.assertNotIn("github-token", settings)


if __name__ == "__main__":
    unittest.main()
