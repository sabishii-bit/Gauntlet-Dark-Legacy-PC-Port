import contextlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import minisign_fixtures
from minisign_fixtures import OFFLINE_STAND_IN, keyring_source, public_line
import payload
from publish_fixtures import STAND_IN_KEYS, ReleaseFolderFixture, github, release_row
import publish_release
from publish_release import (LAUNCHER_TIMEOUT, LIVE_DEADLINE, LIVE_POLL, RATE_LIMIT_POLL, check_live,
                             main as publish_main)
from release import digest

OLDER = "v1.0.0-beta.9"
LINUX = payload.LINUX_PLATFORM
FEED = "http://127.0.0.1:8123/"


class Clock:
    def __init__(self):
        self.now = 0.0
        self.naps = []

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.naps.append(seconds)
        self.now += seconds


class Launcher:
    def __init__(self, test, answers):
        self.test = test
        self.answers = list(answers)
        self.calls = []

    def __call__(self, command, **options):
        program = Path(command[0])
        self.calls.append((list(command), options))
        self.test.assertEqual(program.name, payload.linux_member(self.test.version))
        self.test.assertEqual(program.read_bytes()[:4], b"\x7fELF")
        if os.name == "posix":
            self.test.assertEqual(program.stat().st_mode & 0o777, 0o755)
        answer = self.answers.pop(0)
        if isinstance(answer, BaseException):
            raise answer
        code, text = answer
        return subprocess.CompletedProcess(command, code, text if code == 0 else "", "" if code == 0 else text)


class PublishLiveTests(ReleaseFolderFixture, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.files = {self.tag: {path.name: path.read_bytes() for path in self.assets.iterdir()}}
        older = self.root / "older"
        older.mkdir()
        self.files[OLDER] = {}
        for platform in payload.RELEASE_PLATFORMS:
            listed = older / payload.checksums_asset(OLDER[1:], platform)
            listed.write_bytes(f"{'2' * 64}  {platform}\n".encode("ascii"))
            minisign_fixtures.sign_list(listed, OLDER[1:], OFFLINE_STAND_IN)
            for path in (listed, listed.with_name(listed.name + ".sig")):
                self.files[OLDER][path.name] = path.read_bytes()
        self.rows = [release_row(tag, files=files) for tag, files in self.files.items()]
        self.keyrings = {}
        self.downloads = []

    def report(self, **changes):
        version = self.version
        fields = {"platform": LINUX, "running": version, "releases": "2", "passedOver": "0", "newest": version,
                  "newer": "no"}
        for field, name in (("launcher", payload.launcher_asset(version, LINUX)),
                            ("checksums", payload.checksums_asset(version, LINUX)),
                            ("signature", payload.signature_asset(version, LINUX))):
            fields[field] = f"{name} {len(self.files[self.tag][name])} {digest(self.asset(name))}"
        fields.update(changes)
        return 0, "".join(f"{field}: {value}\n" for field, value in fields.items())

    def download(self, command, **_):
        self.assertEqual(command[:3], ["gh", "release", "download"])
        tag, into = command[3], Path(command[command.index("--dir") + 1])
        names = [command[index + 1] for index, part in enumerate(command) if part == "--pattern"]
        self.downloads.append((tag, names))
        for name in names:
            (into / name).write_bytes(self.files[tag][name])
        return subprocess.CompletedProcess(command, 0)

    def live(self, answers, feed=None):
        launcher = Launcher(self, answers)
        clock = Clock()
        with mock.patch("publish_release.subprocess.check_output",
                        side_effect=github(rows=self.rows, keyrings=self.keyrings)), mock.patch(
                "publish_release.subprocess.run", side_effect=self.download), contextlib.redirect_stdout(
                io.StringIO()) as shown:
            try:
                check_live(self.tag, self.assets, feed, run=launcher, sleep=clock.sleep, clock=clock)
            finally:
                self.launcher, self.clock, self.shown = launcher, clock, shown.getvalue()

    def test_a_published_release_reads_as_launchers_read_it(self):
        self.live([self.report()])
        self.assertEqual(sorted(self.downloads), sorted(
            (tag, [payload.checksums_asset(tag[1:], platform), payload.signature_asset(tag[1:], platform)])
            for tag in self.files for platform in payload.RELEASE_PLATFORMS))
        (command, options), = self.launcher.calls
        self.assertEqual(command[1:], ["--check-feed"])
        environment = options["env"]
        self.assertEqual(sorted(environment), ["HOME", "LANG", "PATH", "XDG_CACHE_HOME", "XDG_CONFIG_HOME",
                                               "XDG_DATA_HOME", "XDG_STATE_HOME"])
        home = Path(environment["HOME"])
        self.assertFalse(home.exists())
        self.assertTrue(all(Path(environment[name]).parent == home for name in environment if name.startswith("XDG")))
        self.assertEqual(options["timeout"], LAUNCHER_TIMEOUT)
        self.assertIn("finds v1.0.0-beta signed", self.shown)
        self.assertEqual(self.clock.naps, [])

    def test_a_draft_or_missing_release_fails_at_once(self):
        for rows in ([dict(self.rows[0], draft=True), self.rows[1]], self.rows[1:]):
            self.rows = rows
            with self.subTest(rows=len(rows)), self.assertRaisesRegex(ValueError, "Release v1.0.0-beta is not published"):
                self.live([self.report()])
            self.assertEqual(self.launcher.calls, [])

    def test_the_feed_is_read_again_until_it_shows_the_new_release(self):
        self.live([self.report(newest=OLDER[1:]), self.report(newest=OLDER[1:]), self.report()])
        self.assertEqual(self.clock.naps, [LIVE_POLL, LIVE_POLL])

    def test_a_release_refusal_fails_at_once_and_a_rate_limit_is_waited_out(self):
        refusal = (f"error: release.incomplete (incomplete): Release asset is incomplete or lacks its GitHub "
                   f"SHA-256 digest: {payload.signature_asset(self.version, LINUX)}\n")
        with self.assertRaisesRegex(ValueError, "refuses the feed: error: release.incomplete"):
            self.live([(1, refusal), self.report()])
        self.assertEqual(self.clock.naps, [])
        limited = "error: net.rateLimited (rateLimited): GitHub's rate limit\n"
        self.live([(1, limited), (1, "error: net.offline (offline): no route\n"),
                   subprocess.TimeoutExpired("launcher", LAUNCHER_TIMEOUT), self.report()])
        self.assertEqual(self.clock.naps, [RATE_LIMIT_POLL, LIVE_POLL, LIVE_POLL])
        for code, text in ((2, "usage: ..."), (1, "a crash\n"), (101, "panicked")):
            with self.subTest(code=code), self.assertRaisesRegex(ValueError, "launcher exited"):
                self.live([(code, text)])

    def test_the_check_gives_up_after_its_deadline_naming_the_last_answer(self):
        limited = (1, "error: net.rateLimited (rateLimited): GitHub's rate limit\n")
        answers = [limited] * (LIVE_DEADLINE // RATE_LIMIT_POLL + 2)
        with self.assertRaisesRegex(ValueError, f"within {LIVE_DEADLINE // 60} minutes; last: error: "
                                                "net.rateLimited .*run this job again later"):
            self.live(answers)
        self.assertLessEqual(self.clock.now, LIVE_DEADLINE)
        self.assertGreater(self.clock.now, LIVE_DEADLINE - RATE_LIMIT_POLL)

    def test_the_launcher_must_find_exactly_the_files_ci_signed(self):
        signature = payload.signature_asset(self.version, LINUX)
        for field, value in (("newer", "yes"), ("running", "1.0.0-beta.1"), ("platform", "windows-x64"),
                             ("signature", f"{signature} 1 {'0' * 64}"), ("checksums", "none")):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, f"reads {field}: "):
                self.live([self.report(**{field: value})])

    def test_each_platforms_published_assets_must_be_the_files_ci_built(self):
        for platform in payload.RELEASE_PLATFORMS:
            for suffix in (".sha256", ".sha256.sig", "-launcher"):
                rows = [release_row(self.tag, files=self.files[self.tag]), self.rows[1]]
                asset = next(asset for asset in rows[0]["assets"]
                             if platform in asset["name"] and suffix in asset["name"])
                asset["digest"] = "sha256:" + "0" * 64
                self.rows = rows
                with self.subTest(name=asset["name"]), self.assertRaisesRegex(
                        ValueError, f"The published {asset['name']} is not the file CI built and signed"):
                    self.live([self.report()])
        rows = [release_row(self.tag, files=self.files[self.tag]), self.rows[1]]
        rows[0]["assets"][-1]["state"] = "starter"
        self.rows = rows
        with self.assertRaisesRegex(ValueError, f"has no sound {rows[0]['assets'][-1]['name']}"):
            self.live([self.report()])

    def test_a_retained_release_whose_signature_launchers_refuse_fails_naming_it(self):
        name = payload.signature_asset(OLDER[1:], payload.WINDOWS_PLATFORM)
        self.files[OLDER][name] = self.files[OLDER][name].replace(b"version:1.0.0-beta.9", b"version:1.0.0-beta.8")
        self.rows = [release_row(tag, files=files) for tag, files in self.files.items()]
        with self.assertRaisesRegex(ValueError, f"The published {name} of {OLDER} is refused by the keyring "
                                                "compiled into v1.0.0-beta: it does not verify"):
            self.live([self.report()])
        self.files[OLDER][name] = b"changed after the listing"
        with self.assertRaisesRegex(ValueError, f"The download of {name} of {OLDER} is not GitHub's file"):
            self.live([self.report()])

    def test_the_new_signature_must_satisfy_every_installed_launchers_keyring(self):
        spare = public_line((b"gdl spare stand-in key, not real", b"GDL-SPAR"))
        self.keyrings = {OLDER: keyring_source((STAND_IN_KEYS[0], spare))}
        with self.assertRaisesRegex(ValueError, f"of {self.tag} is refused by the keyring of {OLDER}: signed by "
                                                "no key"):
            self.live([self.report()])
        self.keyrings = {OLDER: keyring_source((STAND_IN_KEYS[0], spare, STAND_IN_KEYS[1]))}
        self.live([self.report()])
        self.assertIn(f"Signed as launchers require: {payload.signature_asset(self.version, LINUX)}", self.shown)

    def test_a_loopback_feed_goes_to_the_launcher_and_only_with_the_live_check(self):
        self.live([self.report()], feed=FEED)
        self.assertEqual(self.launcher.calls[0][0][1:], ["--check-feed", "--feed", FEED])
        with mock.patch.object(publish_release, "check_live") as live, mock.patch.dict(
                os.environ, {"RELEASE_TAG": self.tag}), mock.patch.object(
                publish_release, "validate_tag", side_effect=lambda tag: tag):
            publish_main(["--check-live", "--feed", FEED])
            publish_main(["--check-live"])
        self.assertEqual([call.args for call in live.call_args_list],
                         [(self.tag, self.root / "release-assets", FEED), (self.tag, self.root / "release-assets", None)])
        for argv in (["--feed", FEED], ["--check", "--check-live"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                publish_main(argv)

    def test_the_local_folder_holds_what_the_published_release_must_match(self):
        answers = [self.report()]
        shutil.rmtree(self.assets)
        with self.assertRaisesRegex(ValueError, "is not the file CI built and signed"):
            self.live(answers)
        self.assertEqual(self.launcher.calls, [])


if __name__ == "__main__":
    unittest.main()
