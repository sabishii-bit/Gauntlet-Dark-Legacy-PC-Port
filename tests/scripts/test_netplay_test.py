import json
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts" / "netplay"))
import netplay_test


class TransportHarnessTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        self.log = self.root / "test.log"

    def write(self, rows):
        self.log.write_text("\n".join(json.dumps(row) for row in rows), encoding="utf-8")

    def test_exit_without_exchange_is_not_a_pass(self):
        self.write([{"event": "passed", "role": "client", "ticks": 120, "ordered_controls": 15}])
        netplay_test.verify_log(self.log, "client", 0)
        for code in (1, -1):
            with self.assertRaises(RuntimeError):
                netplay_test.verify_log(self.log, "client", code)
        for ticks, controls in ((0, 15), (120, 0)):
            self.write([{"event": "passed", "role": "client", "ticks": ticks, "ordered_controls": controls}])
            with self.assertRaises(RuntimeError):
                netplay_test.verify_log(self.log, "client", 0)

    def test_host_requires_each_distinct_peer(self):
        good = [{"event": "passed", "role": "host", "clients": 3},
                *[{"event": "peer_done", "seat": seat, "accepted": 120} for seat in range(3)]]
        self.write(good)
        netplay_test.verify_log(self.log, "host", 0)
        for bad in (good[:-1], good + [good[0]], good[:-1] + [good[1]]):
            self.write(bad)
            with self.assertRaises(RuntimeError):
                netplay_test.verify_log(self.log, "host", 0)

    def test_private_invitations_never_belong_in_diagnostic_logs(self):
        self.write([{"event": "passed", "role": "self-test", "secret": "gdl1-private"}])
        with self.assertRaises(RuntimeError):
            netplay_test.verify_log(self.log, "self-test", 0)

    def test_stop_reaps_a_stuck_child(self):
        child = mock.Mock()
        child.poll.return_value = None
        child.wait.side_effect = [subprocess.TimeoutExpired("child", 3), 0]
        netplay_test.stop(child)
        child.terminate.assert_called_once()
        child.kill.assert_called_once()
        self.assertEqual(child.wait.call_count, 2)

    def test_invitation_wait_detects_host_failure(self):
        child = mock.Mock()
        child.poll.return_value = 1
        with self.assertRaises(RuntimeError):
            netplay_test.wait_invitation(child, self.root / "invite.txt", self.log)

    def test_transport_only_last_client_is_delayed(self):
        times = []
        clock = [0.0]

        def launch(command, **kwargs):
            times.append((command[1], clock[0]))
            process = mock.Mock()
            process.poll.return_value = None
            process.wait.return_value = 0
            return process

        def sleep(seconds):
            clock[0] += seconds

        with mock.patch.object(netplay_test.subprocess, "Popen", side_effect=launch), \
                mock.patch.object(netplay_test, "wait_invitation"), \
                mock.patch.object(netplay_test, "verify_log") as verify, \
                mock.patch.object(netplay_test.time, "sleep", side_effect=sleep), \
                mock.patch.object(netplay_test.time, "monotonic", side_effect=lambda: clock[0]):
            netplay_test.run(self.root / "netplaycheck", self.root, 3, False, join_after=1.5)
        self.assertEqual(times, [("host", 0), ("client", 0), ("client", 0), ("client", 1.5)])
        self.assertEqual(verify.call_count, 4)

    def test_transport_rejects_invalid_late_delays_and_early_host_exit(self):
        for seconds in (-1, 11, float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                netplay_test.validate_delay(seconds)
        host = mock.Mock()
        host.poll.return_value = 1
        with mock.patch.object(netplay_test.subprocess, "Popen", return_value=host) as launch, \
                mock.patch.object(netplay_test, "wait_invitation"), \
                self.assertRaisesRegex(RuntimeError, "before the late client"):
            netplay_test.run(self.root / "netplaycheck", self.root, 1, False, join_after=1.5)
        launch.assert_called_once()

    def test_ci_lints_the_networking_configuration_shipped_in_releases(self):
        root = pathlib.Path(__file__).resolve().parents[2]
        workflow = (root / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        lint = workflow.split("  lint-shards:", 1)[1].split("  lint:", 1)[0]
        self.assertIn("-DGDL_ENABLE_NETPLAY=ON", lint)
        self.assertIn("--target compile_commands", lint)

    def test_transport_build_does_not_add_gcc_module_flags_to_lint_inputs(self):
        with mock.patch.object(netplay_test.devenv, "run") as run:
            netplay_test.build(self.root)
        configure = run.call_args_list[0].args[0]
        self.assertIn("-DCMAKE_CXX_SCAN_FOR_MODULES=OFF", configure)
        self.assertIn("-DGDL_ENABLE_NETPLAY=ON", configure)
        self.assertIn("nativeprobe", run.call_args_list[1].args[0])
        self.assertIn("hardeningprobe", run.call_args_list[1].args[0])
        self.assertIn("addonreadertests", run.call_args_list[1].args[0])


class CheckedLibraryTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)

    def verdict(self, code, marks, ending):
        directory = pathlib.Path(tempfile.mkdtemp(dir=self.root))

        def ended(command, cwd, **kwargs):
            self.assertEqual(command, [str(self.root / "hardeningprobe"), "span", "4", "before", "after"])
            for name in marks:
                (cwd / name).touch()
            return subprocess.CompletedProcess(command, code)

        with mock.patch.object(netplay_test.subprocess, "run", side_effect=ended), \
                mock.patch("builtins.print"):
            netplay_test.verify_checked_read(self.root / "hardeningprobe", directory, "span", 4, ending)

    def test_a_checked_stop_is_a_fast_fail_on_windows_and_an_abort_elsewhere(self):
        self.assertEqual(netplay_test.checked_stop(True), 0xC0000409)
        self.assertEqual(netplay_test.checked_stop(False), -6)

    def test_a_read_past_the_end_must_end_in_exactly_the_checked_stop(self):
        for ending in (0xC0000409, -6):
            self.verdict(ending, ("before",), ending)
            for code in (0, 1, 2, 3, 0xC0000005, -11):
                with self.subTest(ending=ending, code=code), self.assertRaises(RuntimeError):
                    self.verdict(code, ("before",), ending)
            for marks in ((), ("after",), ("before", "after")):
                with self.subTest(ending=ending, marks=marks), self.assertRaises(RuntimeError):
                    self.verdict(ending, marks, ending)

    def test_a_read_in_range_must_pass_and_end_with_zero(self):
        self.verdict(0, ("before", "after"), 0)
        for code, marks in ((0, ("before",)), (0, ("after",)), (0, ()), (1, ("before", "after"))):
            with self.subTest(code=code, marks=marks), self.assertRaises(RuntimeError):
                self.verdict(code, marks, 0)

    def test_every_container_is_read_past_its_end_and_once_in_range(self):
        for windows, stop in ((True, 0xC0000409), (False, -6)):
            with mock.patch.object(netplay_test.devenv, "WINDOWS", windows), \
                    mock.patch.object(netplay_test, "verify_checked_read") as verify:
                netplay_test.verify_checked_library(self.root / "hardeningprobe", self.root)
            self.assertEqual([call.args[2:] for call in verify.call_args_list],
                             [("none", 3, 0), ("span", 4, stop), ("vector", 4, stop), ("array", 4, stop)])

    def test_a_run_reads_the_checked_library_with_the_probe_it_built(self):
        root = self.root.resolve()
        (root / "bin").mkdir()
        for windows, suffix in ((True, ".exe"), (False, "")):
            (root / "bin" / f"netplaycheck{suffix}").touch()
            with self.subTest(windows=windows), \
                    mock.patch.object(netplay_test.devenv, "WINDOWS", windows), \
                    mock.patch.object(netplay_test.subprocess, "run",
                                      return_value=subprocess.CompletedProcess([], 0)), \
                    mock.patch.object(netplay_test, "run"), \
                    mock.patch.object(netplay_test, "verify_log"), \
                    mock.patch.object(netplay_test, "verify_checked_library") as verify, \
                    mock.patch("builtins.print"):
                self.assertEqual(netplay_test.main(["--build-dir", str(root)]), 0)
                verify.assert_called_once_with(root / "bin" / f"hardeningprobe{suffix}", mock.ANY)


class AddonReaderRunTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name).resolve()
        (self.root / "bin").mkdir()

    def calls_of_a_run(self, windows=False, runs=1, reader_seconds=1, reader_code=0):
        suffix = ".exe" if windows else ""
        (self.root / "bin" / f"netplaycheck{suffix}").touch()
        calls = []

        def ended(command, **kwargs):
            name = pathlib.Path(command[0]).name
            calls.append((pathlib.Path(command[0]), command[1:], kwargs["timeout"]))
            seconds, code = (reader_seconds, reader_code) if name.startswith("addonreadertests") else (1, 0)
            if seconds > kwargs["timeout"]:
                raise subprocess.TimeoutExpired(command, kwargs["timeout"])
            if kwargs["check"] and code:
                raise subprocess.CalledProcessError(code, command)
            return subprocess.CompletedProcess(command, code)

        with mock.patch.object(netplay_test.devenv, "WINDOWS", windows), \
                mock.patch.object(netplay_test.subprocess, "run", side_effect=ended), \
                mock.patch.object(netplay_test, "run"), \
                mock.patch.object(netplay_test, "verify_log"), \
                mock.patch.object(netplay_test, "verify_checked_library"), \
                mock.patch("builtins.print"):
            exit_code = netplay_test.main(["--build-dir", str(self.root), "--runs", str(runs)])
        return exit_code, calls

    def test_the_readers_run_once_and_whole_after_the_netplay_tests_whatever_the_runs(self):
        for windows, suffix in ((True, ".exe"), (False, "")):
            for runs in (1, 3):
                with self.subTest(windows=windows, runs=runs):
                    exit_code, calls = self.calls_of_a_run(windows, runs)
                    self.assertEqual(exit_code, 0)
                    self.assertEqual(calls, [
                        (self.root / "bin" / f"netplaytests{suffix}", [], 60),
                        (self.root / "bin" / f"addonreadertests{suffix}", [], 300),
                        (self.root / "bin" / f"netplaycheck{suffix}", ["self-test"], 30)])

    def test_failed_or_endless_reader_tests_fail_the_run(self):
        self.assertEqual(self.calls_of_a_run(reader_seconds=299)[0], 0)
        for ending in ({"reader_code": 1}, {"reader_code": -6}, {"reader_seconds": 301}):
            with self.subTest(**ending):
                self.assertEqual(self.calls_of_a_run(**ending)[0], 1)


if __name__ == "__main__":
    unittest.main()
