"""The launcher script runs cargo where the workspace's own settings apply, and builds outside src."""
import contextlib
import io
import json
import os
import pathlib
import re
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

SCRIPTS = pathlib.Path(__file__).resolve().parents[2] / "scripts"
sys.path.insert(0, str(SCRIPTS))
import launcher  # noqa: E402
import process_tree  # noqa: E402

sys.path.insert(0, str(SCRIPTS / "release"))
from installer.versions import version_order  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[2]
WORKSPACE = ROOT / "src" / "launcher"


def listed(pid, expected, seconds=5):
    """Whether the process table lists `pid`, polled until it matches `expected`."""
    deadline = time.monotonic() + seconds
    while True:
        present = pid in process_tree.table()
        if present == expected or time.monotonic() >= deadline:
            return present
        time.sleep(0.1)


def main_runs(argv, codes):
    """The script's exit code for `argv`, and the calls it made to run, each run standing in for
    a command that exits with the next of `codes`."""
    with mock.patch.object(launcher, "environment", return_value={"PATH": ""}), \
            mock.patch.object(launcher, "stop_on_signals"), \
            mock.patch.object(launcher, "run", side_effect=codes) as run:
        result = launcher.main(argv)
    return result, run.call_args_list


def locked_dependencies(package):
    """The names of the dependencies the workspace's Cargo.lock lists under each locked version of
    `package`, without the version cargo adds to a name while two versions of it are locked."""
    lock = (WORKSPACE / "Cargo.lock").read_text(encoding="utf-8")
    found = []
    for block in re.split(r"^\[\[package\]\]$", lock, flags=re.MULTILINE)[1:]:
        if re.search(r'^name = "(.*)"$', block, re.MULTILINE).group(1) == package:
            dependencies = re.search(r"^dependencies = \[$(.*?)^\]$", block,
                                     re.MULTILINE | re.DOTALL)
            found.append(re.findall(r'^ "([^ "]+)', dependencies.group(1), re.MULTILINE)
                         if dependencies else [])
    return found


class PlanTests(unittest.TestCase):
    def test_check_formats_lints_and_tests_the_whole_workspace(self):
        # Then the crates that carry the test hooks once more, with them on, each crate's own
        # feature named.
        hooked = ["--package", "gdl-release", "--package", "gdl-install", "--package",
                  "gdl-session", "--package", "gdl-launcher-headless"]
        features = ("gdl-release/test-hooks,gdl-install/test-hooks,gdl-session/test-hooks,"
                    "gdl-launcher-headless/test-hooks")
        self.assertEqual(launcher.plan("check"), [
            ["cargo", "fmt", "--all", "--check"],
            ["cargo", "clippy", "--locked", "--workspace", "--all-targets", "--", "-D", "warnings"],
            ["cargo", "test", "--locked", "--workspace"],
            ["cargo", "clippy", "--locked", *hooked, "--features", features, "--all-targets",
             "--", "-D", "warnings"],
            ["cargo", "test", "--locked", *hooked, "--features", features],
        ])

    def test_check_of_one_crate_stays_within_it(self):
        self.assertEqual(launcher.plan("check", packages=["gdl-install"]), [
            ["cargo", "fmt", "--package", "gdl-install", "--check"],
            ["cargo", "clippy", "--locked", "--package", "gdl-install", "--all-targets", "--",
             "-D", "warnings"],
            ["cargo", "test", "--locked", "--package", "gdl-install"],
            ["cargo", "clippy", "--locked", "--package", "gdl-install", "--features",
             "gdl-install/test-hooks", "--all-targets", "--", "-D", "warnings"],
            ["cargo", "test", "--locked", "--package", "gdl-install", "--features",
             "gdl-install/test-hooks"],
        ])

    def test_check_of_several_crates_names_each(self):
        # The test-hooks commands take, in the order named, those of the crates that carry the
        # hooks, each once.
        named = ["--package", "gdl-files", "--package", "gdl-session", "--package", "gdl-release",
                 "--package", "gdl-session"]
        hooked = ["--package", "gdl-session", "--package", "gdl-release"]
        features = "gdl-session/test-hooks,gdl-release/test-hooks"
        packages = ["gdl-files", "gdl-session", "gdl-release", "gdl-session"]
        self.assertEqual(launcher.plan("check", packages=packages), [
            ["cargo", "fmt", *named, "--check"],
            ["cargo", "clippy", "--locked", *named, "--all-targets", "--", "-D", "warnings"],
            ["cargo", "test", "--locked", *named],
            ["cargo", "clippy", "--locked", *hooked, "--features", features, "--all-targets",
             "--", "-D", "warnings"],
            ["cargo", "test", "--locked", *hooked, "--features", features],
        ])

    def test_check_of_a_crate_without_test_hooks_runs_no_feature_pass(self):
        self.assertEqual(launcher.plan("check", packages=["gdl-files"]), [
            ["cargo", "fmt", "--package", "gdl-files", "--check"],
            ["cargo", "clippy", "--locked", "--package", "gdl-files", "--all-targets", "--",
             "-D", "warnings"],
            ["cargo", "test", "--locked", "--package", "gdl-files"],
        ])
        named = ["--package", "gdl-media", "--package", "gdl-fixtures", "--package", "gdl-launcher"]
        self.assertEqual(launcher.plan("check",
                                       packages=["gdl-media", "gdl-fixtures", "gdl-launcher"]), [
            ["cargo", "fmt", *named, "--check"],
            ["cargo", "clippy", "--locked", *named, "--all-targets", "--", "-D", "warnings"],
            ["cargo", "test", "--locked", *named],
        ])

    def test_build_with_test_hooks_uses_its_own_profile(self):
        # The headless program alone, since cargo would give the hooks to every crate a build
        # selects, in the profile that builds into a folder of its own.
        command = ["cargo", "build", "--locked", "--profile", "test-hooks", "--package",
                   "gdl-launcher-headless", "--features", "test-hooks"]
        self.assertEqual(launcher.plan("build", test_hooks=True), [command])
        result, calls = main_runs(["build", "--test-hooks"], [0])
        self.assertEqual(result, 0)
        self.assertEqual([call.args[0] for call in calls], [command])
        self.assertEqual(calls[0].kwargs["cwd"], launcher.WORKSPACE)
        self.assertEqual(launcher.TARGET / launcher.TEST_HOOKS_PROFILE,
                         ROOT / "build" / "launcher" / "test-hooks")
        # The build's exit code is the run's.
        self.assertEqual(main_runs(["build", "--test-hooks"], [101])[0], 101)
        # Neither another profile nor another crate, and only a build takes the hooks.
        for argv in (["build", "--test-hooks", "--release"],
                     ["build", "--release", "--test-hooks"],
                     ["build", "--test-hooks", "--package", "gdl-launcher-headless"],
                     ["build", "--test-hooks", "--package", "gdl-install"],
                     ["check", "--test-hooks"], ["rehearsal-build", "--test-hooks"]):
            with self.subTest(argv=argv), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as refused:
                    main_runs(argv, [])
                self.assertEqual(refused.exception.code, 2)
        for command, packages, release in (("build", ["gdl-launcher-headless"], False),
                                           ("build", None, True), ("check", None, False),
                                           ("run", None, False)):
            with self.subTest(command=command, packages=packages, release=release):
                with self.assertRaises(ValueError):
                    launcher.plan(command, packages=packages, release=release, test_hooks=True)

    def test_build_and_run_take_the_lock_as_it_is(self):
        self.assertEqual(launcher.plan("build", release=True),
                         [["cargo", "build", "--locked", "--workspace", "--release"]])
        self.assertEqual(launcher.plan("run", arguments=["--check-window"]),
                         [["cargo", "run", "--locked", "--package", "gdl-launcher", "--",
                           "--check-window"]])

    def test_build_of_named_packages_stays_within_them(self):
        headless = ["--package", "gdl-launcher-headless"]
        self.assertEqual(launcher.plan("build", packages=["gdl-launcher-headless"], release=True),
                         [["cargo", "build", "--locked", *headless, "--release"]])
        named = ["--package", "gdl-media", "--package", "gdl-extract"]
        self.assertEqual(launcher.plan("build", packages=["gdl-media", "gdl-extract"]),
                         [["cargo", "build", "--locked", *named]])
        # The command line names them as check's does.
        result, calls = main_runs(["build", "--release", "--package", "gdl-launcher-headless"],
                                  [0])
        self.assertEqual(result, 0)
        self.assertEqual([call.args[0] for call in calls],
                         [["cargo", "build", "--locked", *headless, "--release"]])

    def test_check_folder_runs_the_headless_program(self):
        program = ["cargo", "run", "--locked", "--package", "gdl-launcher-headless"]
        folder = os.path.abspath(os.path.join("Games", "Gauntlet Dark Legacy"))
        self.assertEqual(launcher.plan("check-folder", arguments=[folder]),
                         [[*program, "--", "--check-folder", folder]])
        self.assertEqual(launcher.plan("check-folder", release=True, arguments=[folder, "--json"]),
                         [[*program, "--release", "--", "--check-folder", folder, "--json"]])

    def test_parity_runs_the_gate_with_this_python(self):
        gate = ROOT / "scripts" / "checks" / "launcher_parity.py"
        self.assertEqual(launcher.PARITY_GATE, gate)
        self.assertEqual(launcher.plan("parity", arguments=["--verify", "--keep"]),
                         [[sys.executable, str(gate), "--verify", "--keep"]])
        self.assertEqual(launcher.plan("parity"), [[sys.executable, str(gate)]])

    def test_an_unknown_command_is_refused(self):
        with self.assertRaises(ValueError):
            launcher.plan("unpack")


class WindowCommandTests(unittest.TestCase):
    PROGRAM = ["cargo", "run", "--locked", "--package", "gdl-launcher"]

    def test_check_window_runs_the_window_under_xvfb_on_linux_only(self):
        tail = ["--", "--check-window", "--diagnostic-log",
                str(launcher.TARGET / "check-window" / "report.log")]
        displays = ({}, {"DISPLAY": "", "WAYLAND_DISPLAY": ""}, {"DISPLAY": ":1"},
                    {"WAYLAND_DISPLAY": "wayland-0"},
                    {"DISPLAY": "", "WAYLAND_DISPLAY": "wayland-0"})
        for platform in ("linux", "win32", "darwin"):
            for env in displays:
                with self.subTest(platform=platform, env=env), \
                        mock.patch.object(launcher.sys, "platform", platform), \
                        mock.patch.dict(os.environ, env, clear=True):
                    prefix = (["xvfb-run", "-a"] if platform == "linux"
                              and not any(env.values()) else [])
                    for release in (False, True):
                        self.assertEqual(launcher.plan("check-window", release=release),
                                         [[*prefix, *self.PROGRAM,
                                           *(["--release"] if release else []), *tail]])
                    # A supplied child environment, not the caller's display, decides the wrap.
                    self.assertEqual(launcher.plan("check-window", env={"DISPLAY": ":9"}),
                                     [[*self.PROGRAM, *tail]])
                    self.assertEqual(launcher.plan("run", arguments=["--check-window"]),
                                     [[*self.PROGRAM, "--", "--check-window"]])

    def run_check(self, root, argv, code=0, report_text='{"exitCode":0}\n',
                  platform="win32", env=None):
        """Record the child call and synthesize its report, without building or opening a window."""
        given = {"PATH": ""} if env is None else env

        def child(command, child_env, **kwargs):
            report = pathlib.Path(command[command.index("--diagnostic-log") + 1])
            self.assertTrue(report.is_absolute())
            self.assertTrue(report.parent.is_dir())
            self.assertFalse(report.exists())
            if report_text is not None:
                report.write_text(report_text, encoding="utf-8")
            if isinstance(code, BaseException):
                raise code
            return code

        with mock.patch.object(launcher, "TARGET", root), \
                mock.patch.object(launcher, "environment", return_value=given), \
                mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher.sys, "platform", platform), \
                mock.patch.object(launcher, "run", side_effect=child) as run, \
                contextlib.redirect_stdout(io.StringIO()) as out, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            result = launcher.main(["check-window", *argv])
        return result, run.call_args_list, out.getvalue(), err.getvalue()

    def test_check_window_passes_its_log_and_the_floor_folder(self):
        floor = os.path.join("Fixed runtime ä", "WebView2")
        given = {"PATH": "", "WebView2_Browser_Executable_Folder": "old", "kept": "yes"}
        before = dict(os.environ)
        with tempfile.TemporaryDirectory() as folder:
            target = pathlib.Path(folder) / "build ä"
            result, calls, out, err = self.run_check(target, ["--webview2-folder", floor], env=given)
            self.assertEqual((result, out, err), (0, '{"exitCode":0}\n', ""))
            self.assertEqual(calls[0].args[0], [*self.PROGRAM, "--", "--check-window",
                                              "--diagnostic-log",
                                              str(target / "check-window" / "report.log")])
            self.assertEqual(calls[0].args[1], {
                "PATH": "", "kept": "yes",
                "WEBVIEW2_BROWSER_EXECUTABLE_FOLDER": os.path.join(os.getcwd(), floor)})
            self.assertEqual(calls[0].kwargs, {"cwd": launcher.WORKSPACE, "timeout": 300})
            self.assertEqual(launcher.CHECK_WINDOW_TIMEOUT, 300)
            # An absolute path stays one argument, and the release switch belongs to cargo.
            absolute = os.path.join(os.getcwd(), floor)
            _, calls, _, _ = self.run_check(target, ["--webview2-folder", absolute, "--release"])
            self.assertEqual(calls[0].args[0][:7], [*self.PROGRAM, "--release", "--"])
            self.assertEqual(calls[0].args[1][launcher.WEBVIEW2_FOLDER_VARIABLE], absolute)
        self.assertEqual(given, {"PATH": "", "WebView2_Browser_Executable_Folder": "old",
                                 "kept": "yes"})
        self.assertEqual(dict(os.environ), before)

    def test_check_window_passes_the_unwritable_profile_on(self):
        with tempfile.TemporaryDirectory() as folder:
            target = pathlib.Path(folder)
            ordinary = target / "check-window" / "report.log"
            ordinary.parent.mkdir()
            ordinary.write_text("ordinary report", encoding="utf-8")
            unwritable = ordinary.with_name("report-unwritable.log")
            unwritable.write_text("stale report", encoding="utf-8")
            result, calls, _, err = self.run_check(target, ["--profile-unwritable"],
                                                  platform="linux")
            self.assertEqual((result, err), (0, ""))
            self.assertEqual(calls[0].args[0], ["xvfb-run", "-a", *self.PROGRAM, "--",
                                              "--check-window", "--diagnostic-log",
                                              str(unwritable), "--profile-unwritable"])
            self.assertEqual(ordinary.read_text(encoding="utf-8"), "ordinary report")
            self.assertEqual(unwritable.read_text(encoding="utf-8"), '{"exitCode":0}\n')
            _, calls, _, _ = self.run_check(target, [], platform="linux", env={"DISPLAY": ":2"})
            self.assertEqual(calls[0].args[0][:5], self.PROGRAM)
            self.assertEqual(unwritable.read_text(encoding="utf-8"), '{"exitCode":0}\n')

    def test_a_window_report_never_overrides_the_childs_exit_code(self):
        for code in (0, 1, 2, 101, launcher.TIMED_OUT):
            for report_text in ('{"exitCode":0}\n', "start refused: synthetic failure\n", None):
                with self.subTest(code=code, report=report_text), \
                        tempfile.TemporaryDirectory() as folder:
                    target = pathlib.Path(folder)
                    stale = target / "check-window" / "report.log"
                    stale.parent.mkdir()
                    stale.write_text("stale success", encoding="utf-8")
                    result, calls, out, err = self.run_check(target, [], code, report_text)
                    self.assertEqual(result, code)
                    self.assertEqual(len(calls), 1)
                    self.assertEqual(out, report_text or "")
                    self.assertNotIn("stale success", out)
                    self.assertEqual(bool(err), report_text is None)
                    if report_text is None:
                        self.assertIn("no window report was written", err)

    def test_a_window_report_is_printed_after_an_interrupt(self):
        with tempfile.TemporaryDirectory() as folder:
            report = pathlib.Path(folder) / "report.log"

            def interrupted(*args, **kwargs):
                report.write_text("before interrupt\n", encoding="utf-8")
                raise KeyboardInterrupt

            with mock.patch.object(launcher, "run", side_effect=interrupted), \
                    contextlib.redirect_stdout(io.StringIO()) as out, \
                    self.assertRaises(KeyboardInterrupt):
                launcher.check_window(self.PROGRAM, {}, report)
            self.assertEqual(out.getvalue(), "before interrupt\n")

    def test_report_io_failures_are_reported_without_masking_the_childs_status(self):
        with tempfile.TemporaryDirectory() as folder:
            report = pathlib.Path(folder) / "report.log"
            for error in (PermissionError("unreadable"), UnicodeError("invalid text")):
                with self.subTest(error=error), \
                        mock.patch.object(launcher, "run", return_value=2), \
                        mock.patch.object(pathlib.Path, "read_text", side_effect=error), \
                        contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(launcher.check_window(self.PROGRAM, {}, report), 2)
                self.assertIn("cannot read the window report", err.getvalue())
            report.mkdir()
            with mock.patch.object(launcher, "run") as run, \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(launcher.check_window(self.PROGRAM, {}, report), 1)
            run.assert_not_called()
            self.assertIn("cannot prepare the window report", err.getvalue())

    def test_report_preparation_and_reading_refuse_links_and_reparse_points(self):
        with tempfile.TemporaryDirectory() as folder:
            report = pathlib.Path(folder) / "report.log"
            real_lstat = pathlib.Path.lstat
            for mode, attributes in ((stat.S_IFLNK, 0),
                                     (stat.S_IFDIR, stat.FILE_ATTRIBUTE_REPARSE_POINT)):
                for replaced in (report, report.parent):
                    def linked(path):
                        if path == replaced:
                            return mock.Mock(st_mode=mode, st_file_attributes=attributes)
                        return real_lstat(path)

                    with self.subTest(mode=mode, replaced=replaced), \
                            mock.patch.object(pathlib.Path, "lstat", linked), \
                            mock.patch.object(launcher, "run") as run, \
                            contextlib.redirect_stderr(io.StringIO()) as err:
                        self.assertEqual(launcher.check_window(self.PROGRAM, {}, report), 1)
                    run.assert_not_called()
                    self.assertIn("a window report path is a link", err.getvalue())
            with mock.patch.object(launcher, "check_report_path",
                                   side_effect=[None, None, OSError("replaced")]), \
                    mock.patch.object(launcher, "run", return_value=2), \
                    mock.patch.object(pathlib.Path, "read_text") as read, \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(launcher.check_window(self.PROGRAM, {}, report), 2)
            read.assert_not_called()
            self.assertIn("cannot read the window report", err.getvalue())

    def test_preview_lists_and_names_a_state(self):
        for argv, arguments in ((["--list"], ["--list-states"]),
                                (["w1"], ["--preview", "w1"]),
                                (["w6-confirm-remove"], ["--preview", "w6-confirm-remove"])):
            with self.subTest(argv=argv):
                result, calls = main_runs(["preview", *argv], [0])
                self.assertEqual(result, 0)
                self.assertEqual(calls[0].args[0], [*self.PROGRAM, "--", *arguments])
                self.assertEqual(calls[0].kwargs, {"cwd": launcher.WORKSPACE})
        for code in (1, 2):
            self.assertEqual(main_runs(["preview", "--list"], [code])[0], code)

    def test_preview_passes_gpu_off_and_measure_and_forces_cpu_rendering_on_linux_only(self):
        original = dict(os.environ)
        for platform in ("linux", "win32"):
            for gpu_off in (False, True):
                for seconds in (1, 20, launcher.MAX_MEASURE_SECONDS):
                    env = {"PATH": "", "WEBKIT_SKIA_ENABLE_CPU_RENDERING": "0"}
                    gpu = ["--gpu-off"] if gpu_off else []
                    with self.subTest(platform=platform, gpu=gpu_off, seconds=seconds), \
                            mock.patch.object(launcher.sys, "platform", platform), \
                            mock.patch.object(launcher, "environment", return_value=env), \
                            mock.patch.object(launcher, "stop_on_signals"), \
                            mock.patch.object(launcher, "run", return_value=2) as run:
                        self.assertEqual(launcher.main(["preview", "w3-install", *gpu,
                                                        "--measure", str(seconds)]), 2)
                    self.assertEqual(run.call_args.args[0], [*self.PROGRAM, "--", "--preview",
                                                            "w3-install", *gpu, "--measure",
                                                            str(seconds)])
                    expected = "1" if platform == "linux" and gpu_off else "0"
                    self.assertEqual(run.call_args.args[1][launcher.WEBKIT_CPU_VARIABLE], expected)
                    self.assertEqual(env[launcher.WEBKIT_CPU_VARIABLE], "0")
        self.assertEqual(dict(os.environ), original)
        rust = (WORKSPACE / "crates" / "gdl-session" / "src" / "window_args.rs").read_text(
            encoding="utf-8")
        limit = re.search(r"pub const MAX_MEASURE_SECONDS: u32 = ([0-9]+);", rust)
        self.assertIsNotNone(limit)
        self.assertEqual(int(limit.group(1)), launcher.MAX_MEASURE_SECONDS)

    def test_invalid_window_options_run_nothing(self):
        invalid = (["preview"], ["preview", ""], ["preview", "w1", "--list"],
                   ["preview", "--list", "--gpu-off"], ["preview", "--list", "--measure", "1"],
                   ["preview", "w1", "--release"], ["preview", "w1", "w2"],
                   ["check-window", "--webview2-folder", ""],
                   ["check-window", "--webview2-folder"],
                   ["check-window", "--profile-unwritable", "--release"],
                   ["check-window", "--gpu-off"], ["check-window", "--measure", "1"],
                   ["check-window", "--directory", "game"])
        for argv in (*invalid, *(["preview", "w1", "--measure", value]
                                 for value in ("0", "121", "-1", "1.5", "NaN", "", "+1", "١"))):
            with self.subTest(argv=argv), mock.patch.object(launcher, "environment") as env, \
                    mock.patch.object(launcher, "run") as run, \
                    contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                launcher.main(argv)
            self.assertEqual(error.exception.code, 2)
            env.assert_not_called()
            run.assert_not_called()
        with self.assertRaises(ValueError):
            launcher.plan("preview", release=True, arguments=["--preview", "w1"])
        with self.assertRaises(ValueError):
            launcher.plan("check-window", release=True, profile_unwritable=True)


class EnvironmentTests(unittest.TestCase):
    def environment(self, path, rust_bin):
        with mock.patch.object(launcher.devenv, "WINDOWS", True), \
                mock.patch.object(launcher.devenv, "environment", return_value={"PATH": path}), \
                mock.patch.object(launcher.devenv, "rust_bin", return_value=rust_bin):
            return launcher.environment()

    def test_cargo_target_dir_and_home_are_under_build(self):
        env = self.environment("", ROOT / "no-such-folder")
        self.assertEqual(pathlib.Path(env["CARGO_HOME"]), ROOT / "build" / "cargo-home")
        self.assertEqual(pathlib.Path(env["CARGO_TARGET_DIR"]), ROOT / "build" / "launcher")

    def test_rustups_folder_joins_a_path_that_predates_it(self):
        with tempfile.TemporaryDirectory() as folder:
            rust = pathlib.Path(folder)
            env = self.environment("elsewhere", rust)
            self.assertEqual(env["PATH"].split(os.pathsep), [str(rust), "elsewhere"])
            # Already there (in another spelling), it is not added twice.
            spelled = str(rust) + os.sep
            self.assertEqual(self.environment(spelled, rust)["PATH"], spelled)
            # A rustup that is not installed adds nothing.
            self.assertEqual(self.environment("elsewhere", rust / "absent")["PATH"], "elsewhere")

    def test_no_fault_named_in_the_shell_reaches_cargo(self):
        # A build with the test hooks ends itself at the pass GDL_LAUNCHER_FAULT names, so one
        # left exported in the shell would end the check's feature passes where no test asked.
        self.assertEqual(launcher.FAULT_VARIABLE, "GDL_LAUNCHER_FAULT")
        shell = {"PATH": "", "GDL_LAUNCHER_FAULT": "update.move:1", "gdl_launcher_fault": "x",
                 "GDL_LAUNCHER_FAULT_NOTE": "kept"}
        rust = ROOT / "no-such-folder"
        for windows in (True, False):
            with mock.patch.object(launcher.devenv, "WINDOWS", windows), \
                    mock.patch.object(launcher.devenv, "environment", return_value=dict(shell)), \
                    mock.patch.object(launcher.os, "environ", dict(shell)), \
                    mock.patch.object(launcher.devenv, "rust_bin", return_value=rust):
                env = launcher.environment()
            with self.subTest(windows=windows):
                self.assertEqual([name for name in env
                                  if name.upper() == launcher.FAULT_VARIABLE], [])
                self.assertEqual(env["GDL_LAUNCHER_FAULT_NOTE"], "kept")

    def test_cargo_started_inside_the_workspace_builds_into_build_too(self):
        config = (WORKSPACE / ".cargo" / "config.toml").read_text(encoding="utf-8")
        target = re.search(r'^target-dir\s*=\s*"([^"]+)"', config, re.MULTILINE)
        self.assertIsNotNone(target)
        self.assertEqual((WORKSPACE / target.group(1)).resolve(), (ROOT / "build" / "launcher"))

    def test_no_launcher_file_counts_towards_the_online_identity(self):
        # scripts/checks/source_identity.py hashes every C and C++ file under src/.
        suffixes = {".h", ".hpp", ".inl", ".c", ".cpp"}
        found = [path for path in WORKSPACE.rglob("*") if path.suffix in suffixes]
        self.assertEqual(found, [])


class WorkspaceTests(unittest.TestCase):
    def test_the_ui_list_is_what_git_tracks(self):
        # Directory embedding keeps nested names; the committed list prevents an extra local
        # file from silently becoming part of the program.
        if not (ROOT / ".git").exists():
            self.skipTest("the UI inventory comparison needs a Git checkout")
        listed = (WORKSPACE / "desktop" / "ui-files.txt").read_text(encoding="utf-8").splitlines()
        tracked = subprocess.run(["git", "ls-files", "-z", "--", "src/launcher/ui"],
                                 cwd=ROOT, check=True, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, timeout=10,
                                 creationflags=(subprocess.CREATE_NO_WINDOW
                                                if sys.platform == "win32" else 0))
        prefix = "src/launcher/ui/"
        names = tracked.stdout.decode("utf-8").split("\0")[:-1]
        self.assertTrue(names)
        self.assertTrue(all(name.startswith(prefix) for name in names))
        self.assertEqual(listed, sorted((name[len(prefix):] for name in names),
                                       key=lambda name: name.encode("utf-8")))

    def test_the_window_embeds_the_ui_folder_and_can_fetch_its_strings(self):
        config = json.loads((WORKSPACE / "desktop" / "tauri.conf.json").read_text(encoding="utf-8"))
        self.assertEqual(config["build"], {"frontendDist": "../ui"})
        security = config["app"]["security"]
        self.assertEqual(security["csp"],
                         "default-src 'self'; script-src 'self'; style-src 'self'; "
                         "img-src 'self' data: blob:; font-src 'self'; "
                         "connect-src 'self' ipc: http://ipc.localhost; object-src 'none'; "
                         "base-uri 'none'; form-action 'none'")
        self.assertTrue(security["freezePrototype"])

    def test_the_workspace_uses_the_toolchain_the_workflows_pin(self):
        toolchain = (WORKSPACE / "rust-toolchain.toml").read_text(encoding="utf-8")
        channel = re.search(r'^channel\s*=\s*"([^"]+)"', toolchain, re.MULTILINE).group(1)
        workflows = ROOT / ".github" / "workflows"
        pins = set()
        for name in ("ci.yml", "release.yml"):
            text = (workflows / name).read_text(encoding="utf-8")
            pins.update(re.findall(r"""RUSTUP_TOOLCHAIN:\s*["']?([0-9.]+)""", text))
            pins.update(re.findall(r"rustup toolchain install ([0-9.]+)", text))
        self.assertTrue(pins)
        self.assertEqual(pins, {channel})

    def test_the_window_names_its_publisher_rather_than_a_part_of_its_identifier(self):
        # Without a publisher, Tauri names the identifier's second part ("github") as the
        # company in the program's Windows version resource.
        config = json.loads((WORKSPACE / "desktop" / "tauri.conf.json").read_text(encoding="utf-8"))
        publisher = config["bundle"].get("publisher", "")
        self.assertTrue(publisher.strip())
        self.assertNotIn(publisher, config["identifier"].split(".")[:2])

    def test_the_window_takes_its_version_from_the_file_its_build_writes_from_version(self):
        # desktop/build.rs writes gen/version.json from VERSION, and the build fails while the
        # file is missing. A literal here would be a second copy; no version at all would put
        # the crate's 0.0.0 into the Windows version resource and the package information.
        config = json.loads((WORKSPACE / "desktop" / "tauri.conf.json").read_text(encoding="utf-8"))
        self.assertEqual(config.get("version"), "gen/version.json")

    def test_single_instance_starts_one_launcher_for_every_prerelease(self):
        # The single-instance plugin's semver feature adds the version to the name a running
        # launcher registers, a name of its own for every prerelease: a launcher of 1.0.0-beta.1
        # would then open a second window beside one of 1.0.0-beta instead of handing its start
        # over. The lock is resolved with every feature of every workspace crate, so the semver
        # dependency the feature brings shows there whichever manifest turns it on; the plugin's
        # tauri dependency shows that its list was read.
        locked = locked_dependencies("tauri-plugin-single-instance")
        self.assertTrue(locked)
        for names in locked:
            self.assertIn("tauri", names)
            self.assertNotIn("semver", names)

    def test_the_test_hooks_are_the_crates_and_profile_the_script_names(self):
        # The check's test-hooks commands reach every crate that declares the feature, and a
        # test-hooks build's profile builds as a release does, into a folder of its own.
        declaring = []
        for manifest in sorted(WORKSPACE.glob("**/Cargo.toml")):
            if "gen" in manifest.relative_to(WORKSPACE).parts:
                continue
            text = manifest.read_text(encoding="utf-8")
            package = re.search(r'^\[package\]$.*?^name = "([^"]+)"$', text,
                                re.MULTILINE | re.DOTALL)
            features = re.search(r"^\[features\]$(.*?)(?=^\[|\Z)", text,
                                 re.MULTILINE | re.DOTALL)
            if package and features and re.search(r"^test-hooks\s*=", features.group(1),
                                                  re.MULTILINE):
                declaring.append(package.group(1))
        self.assertEqual(sorted(declaring), sorted(launcher.TEST_HOOK_PACKAGES))
        self.assertEqual(launcher.TEST_HOOK_PACKAGES[-1], launcher.HEADLESS_PACKAGE)
        workspace = (WORKSPACE / "Cargo.toml").read_text(encoding="utf-8")
        profile = re.search(r"^\[profile\.test-hooks\]$(.*?)(?=^\[|\Z)", workspace,
                            re.MULTILINE | re.DOTALL)
        self.assertIsNotNone(profile)
        self.assertRegex(profile.group(1), r'(?m)^inherits = "release"$')


class RunTests(unittest.TestCase):
    def run_main(self, argv, codes):
        result, calls = main_runs(argv, codes)
        return result, [call.args[0] for call in calls]

    def test_check_stops_at_the_first_step_that_fails(self):
        result, steps = self.run_main(["check"], [0, 3, 0])
        self.assertEqual(result, 3)
        self.assertEqual([step[1] for step in steps], ["fmt", "clippy"])
        # The test-hooks commands run after the plain ones, and stop the check the same way.
        result, steps = self.run_main(["check"], [0, 0, 0, 4, 0])
        self.assertEqual(result, 4)
        self.assertEqual([step[1] for step in steps], ["fmt", "clippy", "test", "clippy"])
        self.assertIn("--features", steps[-1])
        result, steps = self.run_main(["check", "--package", "gdl-session"], [0, 0, 0, 0, 0])
        self.assertEqual(result, 0)
        self.assertEqual([step[1] for step in steps], ["fmt", "clippy", "test", "clippy", "test"])

    def test_every_named_crate_is_checked(self):
        result, steps = self.run_main(["check", "--package", "gdl-files", "--package", "gdl-media"],
                                      [0, 0, 0])
        self.assertEqual(result, 0)
        for step in steps:
            self.assertIn("gdl-files", step)
            self.assertIn("gdl-media", step)

    def test_run_passes_what_follows_the_separator_to_the_window(self):
        result, steps = self.run_main(["run", "--", "--check-window"], [0])
        self.assertEqual(result, 0)
        self.assertEqual(steps, [["cargo", "run", "--locked", "--package", "gdl-launcher", "--",
                                  "--check-window"]])

    def test_a_missing_cargo_is_reported_rather_than_raised(self):
        with mock.patch.object(launcher.shutil, "which", return_value=None):
            self.assertEqual(launcher.run(["cargo", "build"], {"PATH": ""}), 1)

    def test_cargo_runs_from_the_workspace(self):
        started = mock.Mock()
        started.wait.return_value = 0
        with mock.patch.object(launcher.shutil, "which", return_value="cargo"), \
                mock.patch.object(launcher.process_tree, "start", return_value=started) as start, \
                mock.patch.object(launcher.process_tree, "stop_when_gone"):
            self.assertEqual(launcher.run(["cargo", "build"], {"PATH": "x"}), 0)
            self.assertEqual(start.call_args.kwargs["cwd"], WORKSPACE)
            # A command told to start elsewhere starts there, None being this process's folder,
            # as the parity gate starts.
            for folder in (None, ROOT / "scripts"):
                with self.subTest(folder=folder):
                    self.assertEqual(launcher.run(["cargo", "build"], {"PATH": "x"}, cwd=folder),
                                     0)
                    self.assertEqual(start.call_args.kwargs["cwd"], folder)

    def test_an_interrupt_while_cargo_runs_ends_its_tree(self):
        # A bare wait would hold the interrupt on Windows until cargo exits; the run waits in
        # slices instead, so the interrupt lands while cargo still runs.
        started = mock.Mock()
        started.wait.side_effect = [subprocess.TimeoutExpired("cargo", launcher.WAIT_SLICE),
                                    KeyboardInterrupt()]
        with mock.patch.object(launcher.shutil, "which", return_value="cargo"), \
                mock.patch.object(launcher.process_tree, "start", return_value=started), \
                mock.patch.object(launcher.process_tree, "stop_when_gone"), \
                mock.patch.object(launcher.process_tree, "stop") as stop:
            with self.assertRaises(KeyboardInterrupt):
                launcher.run(["cargo", "run"], {"PATH": "x"})
        stop.assert_called_once_with(started)
        self.assertEqual(started.wait.call_args.kwargs, {"timeout": launcher.WAIT_SLICE})

    def test_extract_runs_the_headless_program_on_absolute_paths(self):
        # Cargo starts the program in the workspace, so a dump and an output named from the
        # developer's own folder are made absolute first. The program holds the dump as the
        # extraction scripts hold one unless --install asks for an installation's strictness.
        program = ["cargo", "run", "--locked", "--package", "gdl-launcher-headless"]
        here = os.getcwd()
        rom = os.path.join("dumps", "Gauntlet Legends (USA).z64")
        disc = os.path.join("dumps", "Gauntlet Legends (USA)", "Gauntlet Legends (USA).cue")
        output = os.path.join("trees", "legends")
        result, steps = self.run_main(["extract", "n64", rom, "--output", output], [0])
        self.assertEqual(result, 0)
        self.assertEqual(steps, [[*program, "--", "--extract", "n64", os.path.join(here, rom),
                                  "--output", os.path.join(here, output), "--strict", "script"]])
        result, steps = self.run_main(["extract", "dreamcast", disc, "--output", output,
                                       "--install", "--release"], [0])
        self.assertEqual(result, 0)
        self.assertEqual(steps, [[*program, "--release", "--", "--extract", "dreamcast",
                                  os.path.join(here, disc), "--output",
                                  os.path.join(here, output)]])
        self.assertTrue(os.path.isabs(steps[0][-3]))
        self.assertTrue(os.path.isabs(steps[0][-1]))
        # A name that ends in a dot or a space reaches the program as it was typed, on every
        # system, so that the program refuses it rather than make a folder of another name, the
        # one Windows would give it as it made the path absolute.
        for name in ("n64.", "n64 ", "n64. "):
            with self.subTest(name=name):
                typed = os.path.join("trees", name)
                _, steps = self.run_main(["extract", "n64", rom, "--output", typed], [0])
                given = steps[0][steps[0].index("--output") + 1]
                self.assertEqual(given, os.path.join(here, typed))
                self.assertTrue(given.endswith(name))
                self.assertTrue(os.path.isabs(given))
        if os.name == "nt":
            # A drive's own relative path starts from that drive's folder, here this one.
            drive = os.path.splitdrive(here)[0]
            _, steps = self.run_main(["extract", "n64", drive + rom, "--output", output], [0])
            self.assertEqual(steps[0][steps[0].index("--output") - 1], os.path.join(here, rom))
        # An empty name names no file or folder: the program is handed it empty, and refuses it
        # with its usage line, rather than being handed this folder as the dump or the output.
        result, steps = self.run_main(["extract", "dreamcast", "", "--output", output], [2])
        self.assertEqual(result, 2)
        self.assertEqual(steps, [[*program, "--", "--extract", "dreamcast", "", "--output",
                                  os.path.join(here, output), "--strict", "script"]])
        _, steps = self.run_main(["extract", "n64", rom, "--output", ""], [2])
        self.assertEqual(steps[0][steps[0].index("--output") + 1], "")
        self.assertEqual(launcher.absolute_as_typed(""), "")
        # A refusal is the program's exit code.
        self.assertEqual(self.run_main(["extract", "n64", rom, "--output", output], [1])[0], 1)
        # Only an expansion the program extracts, and never without --output.
        for argv in (["extract", "gamecube", rom, "--output", output], ["extract", "n64", rom]):
            with self.subTest(argv=argv), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as refused:
                    self.run_main(argv, [])
                self.assertEqual(refused.exception.code, 2)

    def test_check_folder_judges_the_folder_named_from_here(self):
        # Cargo starts the program in the workspace, so a folder named from the developer's own
        # folder is made absolute first; --json goes to the program, --release to cargo.
        program = ["cargo", "run", "--locked", "--package", "gdl-launcher-headless"]
        here = os.getcwd()
        folder = os.path.join("Games", "Gauntlet Dark Legacy")
        result, steps = self.run_main(["check-folder", folder], [0])
        self.assertEqual(result, 0)
        self.assertEqual(steps, [[*program, "--", "--check-folder", os.path.join(here, folder)]])
        result, calls = main_runs(["check-folder", "--json", folder, "--release"], [0])
        self.assertEqual(result, 0)
        self.assertEqual([call.args[0] for call in calls],
                         [[*program, "--release", "--", "--check-folder",
                           os.path.join(here, folder), "--json"]])
        self.assertEqual(calls[0].kwargs["cwd"], launcher.WORKSPACE)
        self.assertTrue(os.path.isabs(calls[0].args[0][-2]))
        # A folder named absolutely already reaches the program as it was given, spaces and all.
        absolute = os.path.abspath(os.path.join("Legends trees", "game"))
        _, steps = self.run_main(["check-folder", absolute], [0])
        self.assertEqual(steps[0][-1], absolute)
        # A name that ends in a dot or a space reaches the program as it was typed, which
        # os.path.abspath would not keep on Windows; the program then names the folder as the
        # system makes it, on Windows without them.
        for name in ("game.", "game ", "game. "):
            with self.subTest(name=name):
                typed = os.path.join("Games", name)
                _, steps = self.run_main(["check-folder", typed], [0])
                self.assertEqual(steps[0][-1], os.path.join(here, typed))
                self.assertTrue(steps[0][-1].endswith(name))
        if os.name == "nt":
            # A drive's own relative path starts from that drive's folder, here this one.
            drive = os.path.splitdrive(here)[0]
            _, steps = self.run_main(["check-folder", drive + folder], [0])
            self.assertEqual(steps[0][-1], os.path.join(here, folder))
        # An empty name names no folder: the program is handed it empty, and refuses it, rather
        # than being handed this folder to probe.
        _, steps = self.run_main(["check-folder", ""], [2])
        self.assertEqual(steps, [[*program, "--", "--check-folder", ""]])
        # The program's exit code is the run's: 1 for a judging that failed, 2 for its usage line.
        for code in (1, 2):
            with self.subTest(code=code):
                self.assertEqual(self.run_main(["check-folder", folder], [code])[0], code)
        # A folder, once, and none of the other commands' options.
        for argv in (["check-folder"], ["check-folder", folder, "elsewhere"],
                     ["check-folder", folder, "--output", "elsewhere"],
                     ["check-folder", folder, "--package", "gdl-files"]):
            with self.subTest(argv=argv), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as refused:
                    self.run_main(argv, [])
                self.assertEqual(refused.exception.code, 2)

    def test_extract_and_parity_pass_their_arguments_through(self):
        # A path that is absolute already reaches the program as it was given, spaces and all,
        # each one argument; cargo, which runs from the workspace, takes --release.
        disc = os.path.abspath(os.path.join("Gauntlet Legends (USA)",
                                            "Gauntlet Legends (USA).cue"))
        output = os.path.abspath(os.path.join("Legends trees", "dreamcast"))
        result, calls = main_runs(["extract", "dreamcast", disc, "--output", output, "--release"],
                                  [0])
        self.assertEqual(result, 0)
        self.assertEqual([call.args[0] for call in calls], [[
            "cargo", "run", "--locked", "--package", "gdl-launcher-headless", "--release", "--",
            "--extract", "dreamcast", disc, "--output", output, "--strict", "script"]])
        self.assertEqual(calls[0].kwargs["cwd"], launcher.WORKSPACE)
        # Every argument after parity is the gate's, as it was given, the options this script
        # takes itself and a separator included; the gate runs from the folder this script was
        # started in, where a relative path given to it means what was typed.
        given = ["--verify", "--platform", "n64", "--n64-rom", os.path.join("dumps", "rom.z64"),
                 "--release", "--package", "gdl-media", "--help", "--", "--keep"]
        result, calls = main_runs(["parity", *given], [0])
        self.assertEqual(result, 0)
        self.assertEqual([call.args[0] for call in calls],
                         [[sys.executable, str(launcher.PARITY_GATE), *given]])
        self.assertIsNone(calls[0].kwargs["cwd"])
        # The gate's exit code is the run's, and an argument before the word is refused rather
        # than handed to the gate.
        self.assertEqual(main_runs(["parity", "--verify"], [1])[0], 1)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as refused:
            main_runs(["--verify", "parity"], [])
        self.assertEqual(refused.exception.code, 2)

    def test_parity_runs_the_gate_in_this_process_environment(self):
        # The gate makes cargo's environment itself, as it does when started by hand. Made again
        # inside cargo's, the developer environment would put back the PATH it was first given,
        # and rustup's folder, added for a shell older than rustup, would be gone.
        with mock.patch.object(launcher, "environment",
                               return_value={"PATH": "cargo's"}) as cargo, \
                mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher, "run", return_value=0) as run, \
                mock.patch.dict(os.environ, {"GDL_LAUNCHER_CALLER": "the caller's"}):
            self.assertEqual(launcher.main(["parity", "--verify"]), 0)
            given = run.call_args.args[1]
            self.assertEqual(given, dict(os.environ))
            self.assertIsNot(given, os.environ)
        cargo.assert_not_called()
        self.assertEqual(given["GDL_LAUNCHER_CALLER"], "the caller's")
        # Cargo's own commands still run in cargo's environment.
        for argv in (["build"], ["extract", "n64", "rom.z64", "--output", "n64"]):
            with self.subTest(argv=argv):
                result, calls = main_runs(argv, [0])
                self.assertEqual(result, 0)
                self.assertEqual(calls[0].args[1], {"PATH": ""})

    def test_a_run_past_its_timeout_ends_cargos_tree(self):
        # Cargo runs in a session of its own, so only the run that holds it can end its tree.
        # This cargo never exits, and the clock moves only as the run waits on it.
        now = [0.0]

        def wait(timeout):
            now[0] += timeout
            raise subprocess.TimeoutExpired("cargo", timeout)

        started = mock.Mock()
        started.wait.side_effect = wait
        timeout = 2.5 * launcher.WAIT_SLICE
        with mock.patch.object(launcher.shutil, "which", return_value="cargo"), \
                mock.patch.object(launcher.process_tree, "start", return_value=started), \
                mock.patch.object(launcher.process_tree, "stop_when_gone"), \
                mock.patch.object(launcher.process_tree, "stop") as stop, \
                mock.patch.object(launcher, "time") as clock, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            clock.monotonic.side_effect = lambda: now[0]
            result = launcher.run(["cargo", "build", "--release"], {"PATH": "x"}, timeout=timeout)
        self.assertEqual(result, launcher.TIMED_OUT)
        stop.assert_called_once_with(started)
        # It waited a slice at a time up to the first slice past its deadline, and no further.
        self.assertEqual(started.wait.call_count, 3)
        self.assertEqual(started.wait.call_args.kwargs, {"timeout": launcher.WAIT_SLICE})
        self.assertEqual(err.getvalue(),
                         f"cargo build --release ran longer than {timeout:g} s and was stopped\n")

    def test_a_run_within_its_timeout_gives_cargos_code(self):
        started = mock.Mock()
        started.wait.side_effect = [subprocess.TimeoutExpired("cargo", launcher.WAIT_SLICE), 3]
        with mock.patch.object(launcher.shutil, "which", return_value="cargo"), \
                mock.patch.object(launcher.process_tree, "start", return_value=started), \
                mock.patch.object(launcher.process_tree, "stop_when_gone"), \
                mock.patch.object(launcher.process_tree, "stop") as stop, \
                mock.patch.object(launcher, "time") as clock:
            clock.monotonic.return_value = 100.0
            self.assertEqual(launcher.run(["cargo", "test"], {"PATH": "x"}, timeout=60), 3)
        stop.assert_not_called()

    def test_the_signals_that_end_a_run_become_an_interrupt(self):
        with mock.patch.object(launcher.signal, "signal") as handler:
            launcher.stop_on_signals()
        registered = {call.args[0]: call.args[1] for call in handler.call_args_list}
        self.assertIn(signal.SIGTERM, registered)
        if hasattr(signal, "SIGHUP"):
            self.assertIn(signal.SIGHUP, registered)
        for stop in registered.values():
            with self.assertRaises(KeyboardInterrupt):
                stop(signal.SIGTERM, None)


class RehearsalTests(unittest.TestCase):
    BUILD = ["cargo", "build", "--locked", "--profile", "test-hooks", "--package",
             "gdl-launcher-headless", "--features", "test-hooks"]

    def test_next_rehearsal_version(self):
        for candidate, following in (("1.0.0-beta", "1.0.0-beta.1"),
                                     ("1.0.0-rc.1", "1.0.0-rc.1.1"),
                                     ("1.0.0", "1.0.1-rehearsal"),
                                     ("1.2.3+build.4", "1.2.4-rehearsal"),
                                     ("1.0.0-beta+exp.sha.5114f85", "1.0.0-beta.1"),
                                     ("0.9.99", "0.9.100-rehearsal")):
            with self.subTest(candidate=candidate):
                self.assertEqual(launcher.next_rehearsal_version(candidate), following)
                self.assertGreater(version_order(following), version_order(candidate))
        # Every version the shared vectors hold valid has a next one, itself a version, that
        # ranks above it; every one they hold invalid is refused.
        vectors = json.loads((ROOT / "tests" / "scripts" / "data" / "semver-vectors.json")
                             .read_text(encoding="utf-8"))
        project = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
        for candidate in (*vectors["strict"]["valid"], project):
            with self.subTest(candidate=candidate):
                following = launcher.next_rehearsal_version(candidate)
                self.assertIsNotNone(launcher.SEMANTIC_VERSION.fullmatch(following))
                self.assertNotIn("+", following)
                self.assertGreater(version_order(following), version_order(candidate))
        for candidate in (*vectors["strict"]["invalid"], "1.0.0-beta\r", "١.0.0"):
            with self.subTest(candidate=candidate), self.assertRaises(ValueError):
                launcher.next_rehearsal_version(candidate)

    def rehearse(self, root, codes, version="1.0.0-beta\r\n", env=None):
        """The rehearsal build's exit code, output and builds in a stand-in build folder under
        `root`, each build standing in for cargo's: it exits with the next of `codes`, writing
        the program it made, which holds the version it carries, unless it fails."""
        target = root / "launcher"
        version_file = root / "VERSION"
        version_file.write_text(version, encoding="utf-8")
        built = target / "test-hooks" / launcher.HEADLESS_PROGRAM
        builds = []
        remaining = list(codes)

        def build(command, build_env, timeout=None, cwd=launcher.WORKSPACE):
            rehearsal = target / "rehearsal"
            builds.append({"command": command, "env": build_env, "cwd": cwd, "timeout": timeout,
                           "rehearsal": sorted(path.relative_to(rehearsal).as_posix()
                                               for path in rehearsal.rglob("*"))})
            code = remaining.pop(0)
            if code == 0:
                override = build_env.get("TAURI_CONFIG")
                built.parent.mkdir(parents=True, exist_ok=True)
                built.write_text(json.loads(override)["version"] if override else "VERSION's",
                                 encoding="utf-8")
            return code

        given = {"PATH": "x", "Tauri_Config": json.dumps({"version": "9.9.9"})}
        with mock.patch.object(launcher, "TARGET", target), \
                mock.patch.object(launcher, "REHEARSAL", target / "rehearsal"), \
                mock.patch.object(launcher, "VERSION_FILE", version_file), \
                mock.patch.object(launcher, "environment", return_value=env or given), \
                mock.patch.object(launcher, "stop_on_signals"), \
                mock.patch.object(launcher, "run", side_effect=build), \
                contextlib.redirect_stdout(io.StringIO()) as out, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            result = launcher.main(["rehearsal-build"])
        return result, out.getvalue(), err.getvalue(), builds

    def test_the_rehearsal_builds_both_versions_apart(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            rehearsal = root / "launcher" / "rehearsal"
            program = launcher.HEADLESS_PROGRAM
            # What an earlier build left in the two version folders goes; another version's
            # folder stays as it was.
            for leftover in ("1.0.0-beta/stale.txt", "1.0.0-beta.1/" + program,
                             "0.9.0/" + program):
                (rehearsal / leftover).parent.mkdir(parents=True, exist_ok=True)
                (rehearsal / leftover).write_text("earlier", encoding="utf-8")
            result, out, err, builds = self.rehearse(root, [0, 0])
            self.assertEqual((result, err), (0, ""))
            # The same test-hooks build twice, from the workspace, both folders made afresh first.
            self.assertEqual([build["command"] for build in builds], [self.BUILD, self.BUILD])
            self.assertEqual([build["cwd"] for build in builds], [launcher.WORKSPACE] * 2)
            self.assertEqual([build["timeout"] for build in builds], [None, None])
            self.assertEqual(builds[0]["rehearsal"],
                             sorted(["0.9.0", "0.9.0/" + program, "1.0.0-beta", "1.0.0-beta.1"]))
            # The first at VERSION's version, whatever version the caller's environment gave,
            # in any letter case; the second at the next.
            self.assertNotIn("TAURI_CONFIG", {name.upper() for name in builds[0]["env"]})
            self.assertEqual(builds[0]["env"], {"PATH": "x"})
            self.assertEqual(json.loads(builds[1]["env"]["TAURI_CONFIG"]),
                             {"version": "1.0.0-beta.1"})
            self.assertEqual({name: value for name, value in builds[1]["env"].items()
                              if name != "TAURI_CONFIG"}, {"PATH": "x"})
            # Each version's program in its folder, alone, and both named, the candidate first.
            candidate = rehearsal / "1.0.0-beta" / program
            following = rehearsal / "1.0.0-beta.1" / program
            self.assertEqual(candidate.read_text(encoding="utf-8"), "VERSION's")
            self.assertEqual(following.read_text(encoding="utf-8"), "1.0.0-beta.1")
            self.assertEqual(sorted(path.relative_to(rehearsal).as_posix()
                                    for path in rehearsal.rglob("*")),
                             sorted(["0.9.0", "0.9.0/" + program, "1.0.0-beta",
                                     "1.0.0-beta/" + program, "1.0.0-beta.1",
                                     "1.0.0-beta.1/" + program]))
            self.assertEqual((rehearsal / "0.9.0" / program).read_text(encoding="utf-8"),
                             "earlier")
            self.assertEqual(out.splitlines(), [str(candidate), str(following)])

    def test_a_failed_rehearsal_build_leaves_no_program_to_rehearse_with(self):
        program = launcher.HEADLESS_PROGRAM
        for codes, left in (([101], []), ([0, 101], ["1.0.0-beta/" + program])):
            with self.subTest(codes=codes), tempfile.TemporaryDirectory() as folder:
                root = pathlib.Path(folder)
                rehearsal = root / "launcher" / "rehearsal"
                for leftover in ("1.0.0-beta/" + program, "1.0.0-beta.1/" + program):
                    (rehearsal / leftover).parent.mkdir(parents=True, exist_ok=True)
                    (rehearsal / leftover).write_text("earlier", encoding="utf-8")
                result, out, _, builds = self.rehearse(root, codes)
                # The failed build's code, nothing built after it, and nothing printed.
                self.assertEqual(result, 101)
                self.assertEqual(len(builds), len(codes))
                self.assertEqual(out, "")
                self.assertEqual(sorted(path.relative_to(rehearsal).as_posix()
                                        for path in rehearsal.rglob("*")),
                                 sorted(["1.0.0-beta", "1.0.0-beta.1", *left]))

    def test_a_version_file_that_holds_no_version_builds_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            result, out, err, builds = self.rehearse(root, [], version="1.0\n")
            self.assertEqual((result, out, builds), (1, "", []))
            self.assertEqual(err, "VERSION: not a semantic version: '1.0'\n")
            self.assertFalse((root / "launcher").exists())


@unittest.skipIf(sys.platform == "win32", "POSIX signals and sessions")
class SignalTreeTests(unittest.TestCase):
    def test_a_terminated_run_ends_cargo_and_what_cargo_started(self):
        # A stand-in for cargo starts a stand-in for rustc and reports its process id; the run
        # that started it is then told to stop, as a closed terminal or a kill would.
        cargo = ("import subprocess, sys, time\n"
                 "rustc = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])\n"
                 "print(rustc.pid, flush=True)\n"
                 "time.sleep(60)\n")
        runner = ("import os, sys\n"
                  f"sys.path.insert(0, {str(SCRIPTS)!r})\n"
                  "import launcher\n"
                  "launcher.stop_on_signals()\n"
                  f"launcher.run([sys.executable, '-c', {cargo!r}], dict(os.environ))\n")
        with subprocess.Popen([sys.executable, "-c", runner], stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, text=True) as process:
            rustc = int(process.stdout.readline())
            self.assertTrue(listed(rustc, True))
            process.send_signal(signal.SIGTERM)
            process.wait(timeout=10)
            self.assertFalse(listed(rustc, False))


if __name__ == "__main__":
    unittest.main()
