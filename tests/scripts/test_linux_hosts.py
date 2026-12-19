from __future__ import annotations

import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import linux_hosts

VERSION = "1.0.1-beta"
DIGEST = "ab" * 32
CACHED = linux_hosts.CONTAINER_BUNDLE + DIGEST
RUNTIME = linux_hosts.RUNTIME_BUNDLE + DIGEST
IMAGE = linux_hosts.HostImage("steamos-3.9", "gdl-linux-host:steamos-3.9", True, False)


def trace(pid: int, program: str, objects, failure: str = "") -> str:
    lines = [f"      {pid}:\tfile=libc.so.6 [0];  needed by {program} [0]"]
    lines += [f"      {pid}:\tcalling init: {path}" for path in objects]
    if failure:
        lines.append(f"      {pid}:\t{failure}")
    lines.append(f"      {pid}:\ttransferring control: {program}")
    lines.append(f"      {pid}:\tcalling fini: {program} [0]")
    return "\n".join(lines) + "\n"


class Started(Exception):
    pass


class LinuxHostsTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.out = Path(folder.name) / "out"
        logs = self.out / "logs"
        logs.mkdir(parents=True)
        steps = ["version", "payload", "written", "reused", "gamescope", "modules", "noexec",
                 "game-ldd", "game-version"]
        (self.out / "steps.txt").write_text("".join(f"== {step} exit=0\n" for step in steps))
        (logs / "version.txt").write_text(f"{VERSION}\n")
        (logs / "payload.txt").write_text(f"Verified {VERSION} (linux-x64)\nFeatures: none\n")
        (logs / "game-ldd.txt").write_text("\tlibstdc++.so.6 => /in/runtime/lib/libstdc++.so.6\n")
        (logs / "game-version.txt").write_text(f"{VERSION}\n")
        (logs / "folders.txt").write_text(f"{CACHED}\n{RUNTIME}\n")
        for name in ("written", "reused", "gamescope", "modules", "noexec"):
            prefix = RUNTIME if name == "noexec" else CACHED
            (logs / f"{name}.stderr").write_text("")
            self.traced(name, prefix)
        (logs / "gamescope.stderr").write_text(linux_hosts.DMABUF_DEFAULT + "\n")
        state = self.out / "state" / "io.github.sabishii-bit.gdl-launcher" / "logs"
        state.mkdir(parents=True)
        (state / "entry.log").write_text(
            f"t copy written path={CACHED} ms=1\nt exec copy={CACHED}\n"
            f"t copy reused path={CACHED} ms=1\n"
            "t skip place=/tmp/nx/io.github.sabishii-bit.gdl-launcher/bin/window why=noexec\n"
            f"t copy written path={RUNTIME} ms=1\n")

    def traced(self, name: str, prefix: str, extra=(), failure: str = "") -> None:
        folder = self.out / "ld" / name
        folder.mkdir(parents=True, exist_ok=True)
        window = f"{prefix}/usr/bin/gdl-launcher"
        (folder / "out.10").write_text(trace(10, window, [
            "/usr/lib/libc.so.6", f"{prefix}/usr/bin/../lib/libgtk-3.so.0", *extra], failure))
        (folder / "out.11").write_text(trace(
            11, "././/lib/x86_64-linux-gnu/webkit2gtk-4.1/WebKitWebProcess",
            ["/usr/lib/libEGL.so.1", f"{prefix}/usr/lib/libwebkit2gtk-4.1.so.0"]))
        (folder / "out.12").write_text(trace(12, "Xvfb", ["/usr/lib/libgtk-3.so.0"]))

    def findings(self):
        return linux_hosts.image_findings(IMAGE, self.out, VERSION)

    def test_a_good_run_has_no_findings(self):
        self.assertEqual(self.findings(), [])

    def test_the_bundles_own_libraries_must_win_over_the_hosts(self):
        self.traced("written", CACHED, ["/usr/lib/libglib-2.0.so.0"])
        self.assertEqual(self.findings(),
                         ["written: gdl-launcher loaded the host's /usr/lib/libglib-2.0.so.0"])

    def test_loader_failures_host_modules_and_missing_elements_are_found(self):
        self.traced("reused", CACHED, failure="/usr/lib/libLLVM.so: version `LIBXML2_2.13' not found")
        self.traced("modules", CACHED, ["/usr/lib/gio/modules/libdconfsettings.so"])
        (self.out / "logs" / "written.stderr").write_text("GStreamer element appsink not found\n")
        found = self.findings()
        self.assertIn("written: GStreamer element appsink not found", found)
        self.assertTrue(any(line.startswith("reused: gdl-launcher:") and "LIBXML2_2.13" in line
                            for line in found), found)
        self.assertIn("modules: a host module was loaded: /usr/lib/gio/modules/libdconfsettings.so",
                      found)

    def test_failed_steps_and_missing_log_lines_are_named(self):
        steps = (self.out / "steps.txt").read_text().replace("== noexec exit=0", "== noexec exit=1")
        (self.out / "steps.txt").write_text(steps.replace("== game-version exit=0",
                                                          "== game-version exit=127"))
        (self.out / "logs" / "gamescope.stderr").write_text("")
        (self.out / "logs" / "game-ldd.txt").write_text("\tlibvulkan.so.1 => not found\n")
        found = self.findings()
        self.assertTrue(any(line.startswith("noexec: the window check exits 1") for line in found))
        self.assertIn(f"the gamescope run's window log lacks {linux_hosts.DMABUF_DEFAULT!r}", found)
        self.assertTrue(any(line.startswith("the game's libraries do not resolve") for line in found))
        self.assertTrue(any(line.startswith("gauntlet --version") for line in found))

    def test_the_steamos_roots_come_from_valves_repositories_alone(self):
        config = linux_hosts.pacman_config("3.9")
        self.assertIn("[jupiter-3.9]\n", config)
        self.assertIn("[extra-3.9]\n", config)
        self.assertEqual(config.count("Server = "), 4)
        self.assertNotIn("archlinux.org", config)
        script = linux_hosts.steamos_root_script("3.7")
        self.assertIn("-Q webkit2gtk-4.1", script)
        self.assertIn("spirv-tools", script)
        self.assertIn("\\$repo", script)
        self.assertIn("libwebkit2gtk-4.1-0", linux_hosts.ubuntu_dockerfile(True))
        self.assertIn("! dpkg -s libwebkit2gtk-4.1-0", linux_hosts.ubuntu_dockerfile(False))

    def test_the_containers_user_writes_the_output_and_the_runner_reads_it_back(self):
        target = self.out.parent / "check"
        started = []

        def docker(*arguments, **_):
            started.append(arguments)
            if os.name != "nt":
                self.assertEqual(stat.S_IMODE(target.stat().st_mode), linux_hosts.OUT_MODE)
            raise Started

        with mock.patch.object(linux_hosts, "docker", docker), self.assertRaises(Started):
            linux_hosts.check_image(IMAGE, self.out / "member", self.out, target, VERSION)
        arguments = started[0]
        self.assertEqual(arguments[arguments.index("--user") + 1], linux_hosts.USER)
        self.assertIn(f"{target.resolve()}:/out", arguments)
        lines = linux_hosts.CHECKS_SCRIPT.strip().splitlines()
        self.assertEqual(lines[-2:], ["chmod -R a+rwX /out/* 2>/dev/null", "exit 0"])

    def test_a_window_run_that_fails_once_is_retried_and_its_first_try_kept(self):
        steps = (self.out / "steps.txt").read_text()
        (self.out / "steps.txt").write_text(steps.replace(
            "== reused exit=0", "== reused-first exit=1\n== reused exit=0"))
        self.assertEqual(self.findings(), [])
        self.assertIn("for try in 1 2; do", linux_hosts.CHECKS_SCRIPT)
        self.assertIn("step $name-first $code", linux_hosts.CHECKS_SCRIPT)

    def test_the_checks_write_their_logs_into_the_given_work_folder(self):
        work = self.out.parent / "out" / "linux-hosts"
        with mock.patch.object(linux_hosts, "extracted_member", return_value=Path("member")), \
                mock.patch.object(linux_hosts, "extracted_runtime", return_value=Path("runtime")), \
                mock.patch.object(linux_hosts, "check_image", return_value=[]):
            results = linux_hosts.check_linux_hosts(self.out, VERSION, work, [IMAGE])
        self.assertEqual(results, {IMAGE.name: []})
        (scratch,) = work.iterdir()
        self.assertTrue(scratch.name.startswith("gdl-linux-hosts-"))
        self.assertTrue((scratch / "results.json").is_file())


if __name__ == "__main__":
    unittest.main()
