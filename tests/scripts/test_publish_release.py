from pathlib import Path
import contextlib
import fnmatch
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import launcher_file
import payload
from payload import version_order
from publish_release import (ALPHA_TAGS, CI_LAUNCHER_JOBS, RETAINED_RELEASES, changelog,
                             changelog_folder, check_publication, is_alpha, main as publish_main,
                             publication_is_prerelease, prune_releases, require_green_ci,
                             require_new_version, retired_releases, validated_assets)
import release
from release import digest, make_payload

SECTIONS_VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                              .read_text(encoding="utf-8"))
PROGRAMS = {payload.WINDOWS_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["pe"]),
            payload.LINUX_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["elf"])}
EXECUTABLES = {payload.WINDOWS_PLATFORM: "gauntlet.exe", payload.LINUX_PLATFORM: "gauntlet"}
OTHER_PLATFORM = {payload.WINDOWS_PLATFORM: payload.LINUX_PLATFORM,
                  payload.LINUX_PLATFORM: payload.WINDOWS_PLATFORM}
UNRELEASED_PLATFORM = "linux-arm64"
BETA_BOUNDARY = json.loads((ROOT / "tests" / "scripts" / "data" / "semver-vectors.json")
                           .read_text(encoding="utf-8"))["betaBoundary"]
LIVE_TAGS = ("v1.4.1-alpha.3", "v1.4.2-alpha.3", "v1.4.3-alpha.3", "v2.0.0-alpha.3",
             "v2.0.1-alpha.3", "v2.1.0-alpha.3", "v2.1.1-alpha.3", "v2.2.0-alpha.3",
             "v3.0.0-alpha.3", "v4.0.0-alpha.3")
FIRST_BETA = "v1.0.0-beta"
GREEN_RUN = "1\tcompleted\tsuccess\n"
GREEN_JOBS = "".join(f"{job}\tsuccess\n" for job in CI_LAUNCHER_JOBS)
RELEASE_WORKFLOW = ROOT / ".github" / "workflows" / "release.yml"
RUNNER_PLATFORMS = {"windows-latest": payload.WINDOWS_PLATFORM, "ubuntu-24.04": payload.LINUX_PLATFORM}
DOCS_ONLY_JOBS = ("What changed\tsuccess\nWindows (MSVC)\tskipped\nLinux (GCC)\tskipped\n"
                  "Netplay transport (${{ matrix.os }})\tskipped\nLauncher (${{ matrix.os }})\tskipped\n"
                  "Lint (clang-tidy)\tsuccess\n")


def github(tags=(), run=GREEN_RUN, jobs=GREEN_JOBS, published=()):
    def answer(command, **_):
        joined = " ".join(command)
        if "/jobs" in joined:
            return jobs
        if "workflows/ci.yml" in joined:
            return run
        if command[-1] == ".[].tag_name":
            return "".join(f"{tag}\n" for tag in tags)
        return "".join(f"{tag}\t{str(draft).lower()}\n" for tag, draft in published)
    return answer


def release_workflow_jobs():
    workflow = RELEASE_WORKFLOW.read_text(encoding="utf-8")
    build = workflow.split("\n  launchers:\n", 1)[1].split("\n  publish:\n", 1)[0]
    return workflow, build, workflow.split("\n  publish:\n", 1)[1]


def tar_member(name, data=b"", kind=tarfile.REGTYPE, link="", mode=payload.LAUNCHER_MODE):
    info = tarfile.TarInfo(name)
    info.type = kind
    info.size = len(data) if kind == tarfile.REGTYPE else 0
    info.mode = mode
    info.linkname = link
    return info, data


class PublishReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl publish tests ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.tag = FIRST_BETA
        self.version = self.tag[1:]
        patcher = mock.patch("publish_release.ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.notes = f"# {self.version}\n\n## Added\n\n## Fixed\n\n- A reviewed gameplay fix.\n"
        self.notes_path = self.root / "docs" / "changelog" / "beta" / f"{self.version}.md"
        self.notes_path.parent.mkdir(parents=True)
        self.notes_path.write_text(self.notes, encoding="utf-8")
        self.assets = self.root / "release-assets"
        self.assets.mkdir()
        for platform in payload.RELEASE_PLATFORMS:
            self.write_licences(platform)
            self.ship(platform, self.launcher(platform))

    def asset(self, name):
        return self.assets / name

    def launcher_path(self, platform):
        return self.asset(payload.launcher_asset(self.version, platform))

    def licences_path(self, platform):
        return self.asset(payload.licences_asset(self.version, platform))

    def list_path(self, platform):
        return self.asset(payload.checksums_asset(self.version, platform))

    def write_licences(self, platform):
        licences = self.licences_path(platform)
        if licences.exists():
            licences.unlink()
        with zipfile.ZipFile(licences, "x") as archive:
            archive.writestr("licenses/project.txt", "GNU GENERAL PUBLIC LICENSE\n")

    def platform_files(self, platform):
        return [self.launcher_path(platform), self.licences_path(platform), self.list_path(platform)]

    def require_platform(self, platform):
        if platform not in payload.RELEASE_PLATFORMS:
            self.skipTest(f"{platform} is not released")

    def runtime(self, platform, version=None, built_for=None, executable=None):
        work = Path(tempfile.mkdtemp(prefix="runtime ", dir=self.root))
        executable = executable or EXECUTABLES[platform]
        files = []
        for name, content in {executable: b"runtime", "VERSION": self.version.encode(),
                              "portable.flag": b"", "data/config.json": b"{}"}.items():
            source = work / "inputs" / name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(content)
            files.append((source, name))
        runtime = work / payload.RUNTIME_SECTION
        make_payload(runtime, files, version or self.version, "test", built_for or platform, executable)
        return runtime

    def launcher(self, platform, program=None, **runtime):
        work = Path(tempfile.mkdtemp(prefix="launcher ", dir=self.root))
        window, headless = work / "window", work / "headless"
        for source in (window, headless):
            source.write_bytes(PROGRAMS[platform] if program is None else program)
        staged = work / "launcher"
        launcher_file.assemble(platform, window, headless, self.runtime(platform, **runtime),
                               staged, bundled=platform == payload.LINUX_PLATFORM)
        return staged

    def ship(self, platform, staged):
        output = self.launcher_path(platform)
        if output.exists():
            output.unlink()
        if platform == payload.LINUX_PLATFORM:
            payload.linux_asset(staged, self.version, output)
        else:
            shutil.copyfile(staged, output)
        self.relist(platform)

    def ship_tar(self, members):
        output = self.launcher_path(payload.LINUX_PLATFORM)
        output.unlink()
        with tarfile.open(output, "x:gz") as archive:
            for info, data in members:
                archive.addfile(info, io.BytesIO(data) if info.isreg() else None)
        self.relist(payload.LINUX_PLATFORM)

    def list_text(self, platform):
        return "".join(f"{digest(path)}  {path.name}\n" for path in self.platform_files(platform)[:2])

    def relist(self, platform, text=None):
        self.list_path(platform).write_bytes((self.list_text(platform) if text is None else text)
                                             .encode("utf-8"))

    def refused(self, pattern):
        return self.assertRaisesRegex(ValueError, pattern)

    def test_changelog_is_required_and_has_the_matching_version(self):
        self.assertEqual(changelog(self.tag), self.notes.strip())
        for invalid in ("", f"# {self.version}\n\n", f"# {self.version}.1\n\nWrong version."):
            with self.subTest(notes=invalid):
                self.notes_path.write_text(invalid, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "matching version"):
                    changelog(self.tag)
        self.notes_path.unlink()
        with self.assertRaisesRegex(ValueError, "Missing release changelog"):
            changelog(self.tag)

    def test_changelog_allows_only_added_then_fixed_without_introductory_details(self):
        for body in (
                "Changes since the last release.\n\n## Added\n\n## Fixed\n\n- A fix.",
                "## Fixed\n\n- A fix.\n\n## Added",
                "## Added\n\n- A feature.\n\n## Fixed\n\n## Development\n\n- Notes.",
                "## Added\n\n- A feature.\n\n## Fixed\n\n  ### More details\n\n- Notes.",
                "## Added\n\n- A feature.\n\n## Fixed\n\n## Added\n\n- More.",
                "## Added\n\n- A feature.",
                "## Added\n\n## Fixed"):
            with self.subTest(body=body):
                self.notes_path.write_text(f"# {self.version}\n\n{body}\n", encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "Added.*Fixed"):
                    changelog(self.tag)

    def test_changelog_refuses_a_tag_that_is_not_a_version(self):
        for tag in ("main", "0.1.0-alpha.1", "v../../outside", "v1.0.0/../../outside"):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                changelog(tag)

    def test_current_version_has_a_changelog(self):
        tag = "v" + (ROOT / "VERSION").read_text(encoding="utf-8").strip()
        with mock.patch("publish_release.ROOT", ROOT):
            self.assertTrue(changelog(tag).startswith(f"# {tag[1:]}\n"))

    def test_the_changelog_folder_is_named_by_the_versions_channel(self):
        folders = self.root / "docs" / "changelog"
        for version, channel in (("1.0.0-alpha.3", "alpha"), ("1.0.0-beta", "beta"),
                                 ("1.0.0-rc.1", "rc"), ("1.0.0", "stable"),
                                 ("1.0.0+build.2", "stable"), ("1.0.0-Beta.2", "beta"),
                                 ("1.0.0-alpha3.x", "alpha")):
            with self.subTest(version=version):
                self.assertEqual(changelog_folder(version).relative_to(folders).as_posix(), channel)
        for version in ("1.0.0-1", "1.0.0-0.alpha", "1.0.0--beta", "v1.0.0-beta", "main",
                        "../1.0.0"):
            with self.subTest(version=version), self.refused("changelog folder|no release channel"):
                changelog_folder(version)

    def test_a_version_without_a_channel_has_no_changelog_or_policy(self):
        tag = "v1.0.0-1"
        with self.refused("no release channel"):
            changelog(tag)
        with self.refused("no release channel"):
            publication_is_prerelease(tag)

    def test_a_changelog_or_policy_outside_its_channel_folder_is_refused(self):
        folders = self.root / "docs" / "changelog"
        policy = json.dumps({"version": self.version, "prerelease": False})
        for stray in (folders / f"{self.version}.release.json",
                      folders / "alpha" / f"{self.version}.release.json",
                      folders / "beta" / "old" / f"{self.version}.release.json"):
            with self.subTest(stray=stray):
                stray.parent.mkdir(exist_ok=True)
                stray.write_text(policy, encoding="utf-8")
                with self.refused("outside its channel folder"):
                    publication_is_prerelease(self.tag)
                stray.unlink()
        for stray in (folders / f"{self.version}.md", folders / "alpha" / f"{self.version}.md"):
            with self.subTest(stray=stray):
                stray.write_text(self.notes, encoding="utf-8")
                with self.refused("outside its channel folder"):
                    changelog(self.tag)
                stray.unlink()
        self.assertEqual(changelog(self.tag), self.notes.strip())
        self.assertTrue(publication_is_prerelease(self.tag))

    def test_a_channel_folder_named_in_another_letter_case_is_refused(self):
        self.notes_path.with_suffix(".release.json").write_text(
            json.dumps({"version": self.version, "prerelease": False}), encoding="utf-8")
        self.notes_path.parent.rename(self.notes_path.parent.with_name("Beta"))
        with self.refused("outside its channel folder"):
            changelog(self.tag)
        with self.refused("outside its channel folder"):
            publication_is_prerelease(self.tag)

    def test_a_policy_outside_its_channel_folder_blocks_preflight_before_remote_operations(self):
        (self.root / "docs" / "changelog" / f"{self.version}.release.json").write_text(
            json.dumps({"version": self.version, "prerelease": False}), encoding="utf-8")
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output") as query, mock.patch(
                "publish_release.subprocess.run") as publish:
            with self.refused("outside its channel folder"):
                publish_main(["--check"])
            query.assert_not_called()
            publish.assert_not_called()

    def test_all_checked_in_changelogs_follow_the_same_structure(self):
        folders = ROOT / "docs" / "changelog"
        self.assertEqual(sorted(path.name for path in folders.iterdir() if not path.is_dir()), [])
        notes = sorted(folders.glob("**/*.md"))
        self.assertTrue(notes)
        with mock.patch("publish_release.ROOT", ROOT):
            for path in notes:
                with self.subTest(version=path.stem):
                    self.assertEqual(path.parent.as_posix(), changelog_folder(path.stem).as_posix())
                    self.assertTrue(changelog(f"v{path.stem}").startswith(f"# {path.stem}\n"))

    def test_every_checked_in_release_policy_is_valid_and_has_its_notes(self):
        policies = sorted((ROOT / "docs" / "changelog").glob("**/*.release.json"))
        self.assertTrue(policies)
        with mock.patch("publish_release.ROOT", ROOT):
            for path in policies:
                version = path.name[:-len(".release.json")]
                with self.subTest(version=version):
                    self.assertEqual(path.parent.as_posix(), changelog_folder(version).as_posix())
                    self.assertIsInstance(publication_is_prerelease(f"v{version}"), bool)
                    self.assertTrue((path.parent / f"{version}.md").is_file())

    def test_missing_changelog_blocks_preflight_before_remote_operations(self):
        self.notes_path.unlink()
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output") as query, mock.patch(
                "publish_release.subprocess.run") as publish:
            with self.assertRaisesRegex(ValueError, "Missing release changelog"):
                publish_main(["--check"])
            query.assert_not_called()
            publish.assert_not_called()

    def test_the_closed_alpha_line_is_the_shared_vectors_beta_boundary(self):
        self.assertEqual(len(ALPHA_TAGS), 27)
        self.assertEqual(ALPHA_TAGS, frozenset(BETA_BOUNDARY["below"]) | frozenset(BETA_BOUNDARY["above"]))
        self.assertLessEqual(set(LIVE_TAGS), ALPHA_TAGS)

    def test_the_first_beta_is_new_and_no_alpha_version_is_published_again(self):
        require_new_version(FIRST_BETA, LIVE_TAGS)
        require_new_version(FIRST_BETA, sorted(ALPHA_TAGS))
        for tag in (*sorted(ALPHA_TAGS), "v1.4.1-alpha.3+x"):
            with self.subTest(tag=tag), self.assertRaisesRegex(ValueError, "closed alpha line"):
                require_new_version(tag, [])

    def test_version_must_increase_without_reusing_a_published_or_draft_release(self):
        for candidate, existing in (
                ("v1.0.0-beta.2", "v1.0.0-beta.2"),
                ("v1.0.0-beta.1", "v1.0.0-beta.2"),
                ("v1.0.0-beta.3", "v1.1.0-beta.1"),
                (FIRST_BETA, "v1.0.0-beta.1")):
            with self.subTest(candidate=candidate, existing=existing), self.assertRaises(ValueError):
                require_new_version(candidate, [existing])
        require_new_version("v1.0.0-beta.10", ["v1.0.0-beta.9"])
        require_new_version("v1.1.0-beta.1", ["v1.0.0-beta.99"])
        require_new_version(self.tag, [])
        for candidate, existing in (("v1.0.0-beta.1", FIRST_BETA),
                                    ("v1.0.0-rc.1", "v1.0.0-beta.9"),
                                    ("v1.0.0", "v1.0.0-rc.1"),
                                    ("v1.0.1", "v1.0.0"),
                                    ("v1.1.0-beta.1", "v1.0.1")):
            with self.subTest(candidate=candidate):
                require_new_version(candidate, [existing, *LIVE_TAGS])
                with self.assertRaises(ValueError):
                    require_new_version(existing, [candidate])
        with self.assertRaises(ValueError):
            require_new_version("v1.0.0+build.2", ["v1.0.0+build.1"])

    def test_manual_and_branch_runs_cannot_publish(self):
        for event, ref in (("workflow_dispatch", "refs/heads/main"),
                           ("workflow_dispatch", f"refs/tags/{self.tag}"),
                           ("push", "refs/heads/main"),
                           ("push", "refs/tags/v1.0.0-beta.1")):
            with self.subTest(event=event, ref=ref), mock.patch.dict(os.environ, {
                    "GITHUB_EVENT_NAME": event, "GITHUB_REF": ref, "RELEASE_TAG": self.tag}), mock.patch(
                    "publish_release.validate_tag", return_value=self.tag), mock.patch(
                    "publish_release.subprocess.check_output") as query, mock.patch(
                    "publish_release.subprocess.run") as publish:
                with self.assertRaises(ValueError):
                    publish_main([])
                query.assert_not_called()
                publish.assert_not_called()

    def test_duplicate_release_or_failed_remote_check_never_publishes(self):
        for result in (self.tag + "\n", subprocess.CalledProcessError(1, "gh api")):
            with self.subTest(result=result), mock.patch.dict(os.environ, {
                    "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                    "RELEASE_TAG": self.tag}), mock.patch(
                    "publish_release.validate_tag", return_value=self.tag), mock.patch(
                    "publish_release.subprocess.check_output", side_effect=[result]), mock.patch(
                    "publish_release.subprocess.run") as publish:
                with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                    publish_main([])
                publish.assert_not_called()

    def test_preflight_is_read_only_and_publication_creates_but_never_updates(self):
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag, "GITHUB_SHA": "abc123"}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output",
                side_effect=github(published=[(self.tag, False)])) as query, mock.patch(
                "publish_release.subprocess.run") as publish:
            self.assertEqual(check_publication(), self.tag)
            self.assertIn("--paginate", query.call_args_list[0].args[0])
            self.assertIn("head_sha=abc123", query.call_args_list[1].args[0][2])
            publish_main(["--check"])
            publish.assert_not_called()
            with mock.patch("publish_release.validated_assets", return_value=[self.root / "launcher.exe"]):
                def inspect_notes(command, **kwargs):
                    notes = Path(command[command.index("--notes-file") + 1]).read_text(encoding="utf-8")
                    self.assertEqual(notes, self.notes)
                    self.assertNotIn("## Installation and updates", notes)
                    self.assertNotIn("--generate-notes", command)
                publish.side_effect = inspect_notes
                publish_main([])
            publish.assert_called_once()
            command = publish.call_args.args[0]
            self.assertEqual(command[:4], ["gh", "release", "create", self.tag])
            self.assertIn("--verify-tag", command)
            self.assertNotIn("--clobber", command)

    def test_the_first_publication_ranks_above_the_alphas_and_retires_the_lowest(self):
        self.notes_path.with_suffix(".release.json").write_text(
            json.dumps({"version": self.version, "prerelease": False}, indent=2) + "\n", encoding="utf-8")
        answer = github(tags=LIVE_TAGS, published=[(tag, False) for tag in (*LIVE_TAGS, self.tag)])
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag, "GITHUB_SHA": "f" * 40}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output", side_effect=answer), mock.patch(
                "publish_release.subprocess.run") as run:
            publish_main([])
        commands = [call.args[0] for call in run.call_args_list]
        create = commands[0]
        self.assertEqual(create[:4], ["gh", "release", "create", self.tag])
        self.assertIn("--verify-tag", create)
        self.assertIn("--latest", create)
        self.assertNotIn("--prerelease", create)
        self.assertNotIn("--clobber", create)
        self.assertEqual(create[create.index("--notes-file") + 2:],
                         [str(path) for platform in payload.RELEASE_PLATFORMS
                          for path in self.platform_files(platform)])
        self.assertEqual(commands[1:], [["gh", "release", "delete", "v1.4.1-alpha.3", "--yes"]])

    def test_the_first_beta_retires_the_lowest_live_alpha(self):
        self.assertEqual(retired_releases([(tag, False) for tag in (*LIVE_TAGS, FIRST_BETA)]),
                         ["v1.4.1-alpha.3"])

    def test_each_new_line_release_retires_the_lowest_alpha_left(self):
        alphas = sorted(LIVE_TAGS, key=version_order)
        new_line = [FIRST_BETA, *(f"v1.0.0-beta.{number}" for number in range(1, RETAINED_RELEASES + 1))]
        published = list(LIVE_TAGS)
        for count, tag in enumerate(new_line, 1):
            published.append(tag)
            retired = retired_releases([(published_tag, False) for published_tag in published])
            expected = alphas[count - 1] if count <= len(alphas) else new_line[count - 1 - RETAINED_RELEASES]
            with self.subTest(tag=tag):
                self.assertEqual(retired, [expected])
            published.remove(expected)
            if count == len(alphas):
                self.assertFalse(any(is_alpha(published_tag) for published_tag in published))
        self.assertEqual(sorted(published, key=version_order), new_line[1:])

    def test_only_the_ten_highest_ranked_versions_stay_published(self):
        rows = [(f"v1.{minor}.0", False) for minor in range(9)]
        rows += [("v4.0.0-alpha.3", False), ("v3.0.0-alpha.3", False), ("v2.2.0-alpha.3", False)]
        rows += [("v2.0.0", True), ("nightly", False)]
        retired = retired_releases(rows)
        self.assertEqual(RETAINED_RELEASES, 10)
        self.assertEqual(retired, ["v3.0.0-alpha.3", "v2.2.0-alpha.3"])
        self.assertEqual(retired_releases(rows, keep=12), [])
        self.assertEqual(retired_releases([], keep=1), [])
        listing = "\n".join(f"{tag}\t{str(draft).lower()}" for tag, draft in rows) + "\n"
        with mock.patch("publish_release.subprocess.check_output", return_value=listing) as query, mock.patch(
                "publish_release.subprocess.run") as delete:
            self.assertEqual(prune_releases(), retired)
            self.assertIn("--paginate", query.call_args.args[0])
            self.assertEqual([call.args[0] for call in delete.call_args_list],
                             [["gh", "release", "delete", tag, "--yes"] for tag in retired])
            for call in delete.call_args_list:
                self.assertNotIn("--cleanup-tag", call.args[0])

    def test_release_waits_for_green_ci_on_the_tagged_commit(self):
        naps = []
        runs = iter(["1\tin_progress\t\n", GREEN_RUN])
        def answer(command, **_):
            return GREEN_JOBS if "/jobs" in " ".join(command) else next(runs)
        with mock.patch("publish_release.subprocess.check_output", side_effect=answer):
            require_green_ci("abc", wait_minutes=5, poll_seconds=7, sleep=naps.append)
        self.assertEqual(naps, [7])
        for rows, message in (("1\tcompleted\tfailure\n", "concluded 'failure'"),
                              ("1\tcompleted\tcancelled\n", "concluded 'cancelled'"),
                              ("", "No CI run")):
            with self.subTest(rows=rows), mock.patch(
                    "publish_release.subprocess.check_output", side_effect=github(run=rows)):
                with self.assertRaisesRegex(ValueError, message):
                    require_green_ci("abc", sleep=naps.append)
        with mock.patch("publish_release.subprocess.check_output", side_effect=github(run="1\tqueued\t\n")), \
                mock.patch("publish_release.time.monotonic", side_effect=[0, 0, 10000]):
            with self.assertRaisesRegex(ValueError, "still 'queued'"):
                require_green_ci("abc", wait_minutes=1, sleep=naps.append)
        with mock.patch("publish_release.subprocess.check_output", side_effect=github()) as query:
            require_green_ci("abc", sleep=naps.append)
        jobs = query.call_args_list[1].args[0]
        self.assertIn("--paginate", jobs)
        self.assertIn("repos/{owner}/{repo}/actions/runs/1/jobs?per_page=100", jobs)

    def test_a_green_run_that_skipped_the_launcher_jobs_refuses_the_release(self):
        for jobs in (DOCS_ONLY_JOBS,
                     f"{CI_LAUNCHER_JOBS[0]}\tsuccess\n{CI_LAUNCHER_JOBS[1]}\tcancelled\n",
                     f"{CI_LAUNCHER_JOBS[0]}\tsuccess\n",
                     ""):
            with self.subTest(jobs=jobs), mock.patch(
                    "publish_release.subprocess.check_output", side_effect=github(jobs=jobs)):
                with self.assertRaisesRegex(ValueError, "launcher's tests"):
                    require_green_ci("abc", sleep=lambda _: None)

    def test_the_required_jobs_are_the_names_ci_gives_its_launcher_jobs(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        job = workflow.split("\n  launcher:\n", 1)[1]
        name = re.search(r"^    name: (.+)$", job, re.MULTILINE)[1]
        systems = re.search(r"^        os: \[(.+)\]$", job, re.MULTILINE)[1].split(", ")
        self.assertEqual(CI_LAUNCHER_JOBS,
                         tuple(name.replace("${{ matrix.os }}", system) for system in systems))

    def test_red_ci_blocks_the_release_before_any_build(self):
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag, "GITHUB_SHA": "abc123"}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output",
                side_effect=github(run="1\tcompleted\tfailure\n")), mock.patch(
                "publish_release.subprocess.run") as publish:
            with self.assertRaisesRegex(ValueError, "green run"):
                publish_main(["--check"])
            publish.assert_not_called()

    def test_publication_classifies_stable_and_prerelease_from_semver(self):
        for tag, channel, prerelease in (("v1.0.0-alpha.1", "alpha", True),
                                         ("v1.0.0-beta.1", "beta", True),
                                         ("v1.0.0-rc.1", "rc", True), ("v1.0.0", "stable", False),
                                         ("v1.0.0+build-tag", "stable", False)):
            notes = self.root / "docs" / "changelog" / channel / f"{tag[1:]}.md"
            notes.parent.mkdir(exist_ok=True)
            notes.write_text(f"# {tag[1:]}\n\n## Added\n\n## Fixed\n\n- Reviewed changes.\n",
                             encoding="utf-8")
            with self.subTest(tag=tag), mock.patch("publish_release.check_publication", return_value=tag), mock.patch(
                    "publish_release.validated_assets", return_value=[self.root / "launcher.exe"]), mock.patch(
                    "publish_release.subprocess.check_output", return_value=f"{tag}\tfalse\n"), mock.patch(
                    "publish_release.subprocess.run") as publish:
                publish_main([])
                publish.assert_called_once()
                command = publish.call_args.args[0]
                self.assertEqual(command[:4], ["gh", "release", "create", tag])
                self.assertEqual("--prerelease" in command, prerelease)
                self.assertNotIn("--clobber", command)

    def test_a_prerelease_version_can_be_published_as_the_latest_release(self):
        policy = self.notes_path.with_suffix(".release.json")
        policy.write_text(json.dumps({"version": self.version, "prerelease": False}), encoding="utf-8")
        with mock.patch("publish_release.check_publication", return_value=self.tag), mock.patch(
                "publish_release.validated_assets", return_value=[self.root / "launcher.exe"]), mock.patch(
                "publish_release.subprocess.check_output", return_value=f"{self.tag}\tfalse\n"), mock.patch(
                "publish_release.subprocess.run") as publish:
            publish_main([])
        publish.assert_called_once()
        command = publish.call_args.args[0]
        self.assertEqual(command[:4], ["gh", "release", "create", self.tag])
        self.assertIn("--latest", command)
        self.assertNotIn("--prerelease", command)

    def test_release_policy_rejects_stale_versions_and_non_boolean_flags(self):
        policy = self.notes_path.with_suffix(".release.json")
        for value in ({"version": "0.0.0", "prerelease": False},
                      {"version": self.version, "prerelease": "false"},
                      {"version": self.version, "prerelease": 0}, []):
            with self.subTest(value=value):
                policy.write_text(json.dumps(value), encoding="utf-8")
                with self.assertRaises(ValueError):
                    publication_is_prerelease(self.tag)

    def test_release_workflow_has_no_branch_push_and_serializes_all_versions(self):
        workflow = (ROOT / ".github/workflows/release.yml").read_text()
        triggers = workflow.split("permissions:", 1)[0]
        self.assertIn("tags: ['v*']", triggers)
        self.assertNotIn("branches:", triggers)
        self.assertIn("group: release\n  cancel-in-progress: false", workflow)
        self.assertIn("needs: preflight", workflow)
        publication = workflow.split("  publish:", 1)[1]
        self.assertIn("if: github.event_name == 'push' && startsWith(github.ref, 'refs/tags/')", publication)
        self.assertIn("needs: launchers", publication)

    def test_manual_rebuild_can_select_source_without_bypassing_publication_guard(self):
        workflow = (ROOT / ".github/workflows/release.yml").read_text()
        inputs = workflow.split("  workflow_dispatch:", 1)[1].split("permissions:", 1)[0]
        self.assertIn("source_ref:", inputs)
        self.assertIn("required: false", inputs)
        launchers = workflow.split("  launchers:", 1)[1].split("  publish:", 1)[0]
        self.assertIn("ref: ${{ inputs.source_ref || github.ref }}", launchers)
        publication = workflow.split("  publish:", 1)[1]
        self.assertIn("if: github.event_name == 'push' && startsWith(github.ref, 'refs/tags/')", publication)
        self.assertNotIn("inputs.source_ref", publication)

    def test_the_release_build_runs_once_for_each_released_platform(self):
        _, build, _ = release_workflow_jobs()
        systems = re.search(r"^        os: \[(.+)\]$", build, re.MULTILINE)[1].split(", ")
        self.assertEqual(tuple(RUNNER_PLATFORMS.get(system, system) for system in systems),
                         payload.RELEASE_PLATFORMS)

    def test_the_publish_job_downloads_only_the_launcher_assets(self):
        _, build, publication = release_workflow_jobs()
        uploads, gates = {}, {}
        for step in build.split("\n      - ")[1:]:
            if "uses: actions/upload-artifact@" in step:
                name = re.search(r"^          name: (.+)$", step, re.MULTILINE)[1]
                uploads[name] = re.search(r"^          path: (.+)$", step, re.MULTILINE)[1]
                gate = re.search(r"^(?:        )?if: (.+)$", step, re.MULTILINE)
                gates[name] = gate[1] if gate else None
        pattern = re.search(r"^          pattern: (.+)$", publication, re.MULTILINE)[1]
        downloaded = [name for name in uploads if fnmatch.fnmatchcase(name, pattern)]
        self.assertEqual([uploads[name] for name in downloaded], ["out/releases/*"])
        self.assertIsNone(gates[downloaded[0]])
        linux_gates = {"runner.os == 'Linux'"} if payload.LINUX_PLATFORM in payload.RELEASE_PLATFORMS else set()
        self.assertEqual({gates[name] for name, path in uploads.items() if path == "out/debug/*"}, linux_gates)

    def test_the_release_build_sets_up_the_launcher_and_installs_no_python_packages(self):
        workflow, build, _ = release_workflow_jobs()
        self.assertEqual(re.findall(r"run: python scripts/setup\.py (.+)$", build, re.MULTILINE),
                         ["--yes --no-build --launcher"])
        for word in ("pip install", "requirements.txt", "QT_QPA_PLATFORM"):
            self.assertNotIn(word, workflow)

    def test_every_release_command_the_workflow_runs_is_one_release_py_accepts(self):
        workflow, _, _ = release_workflow_jobs()
        commands = sorted(set(re.findall(r"python scripts/release/release\.py ([\w-]+)", workflow)))
        self.assertIn("check-launcher-tools", commands)
        exits = [(command, 0) for command in commands] + [("check-installer-tools", 2)]
        for command, code in exits:
            with self.subTest(command=command), mock.patch.object(
                    sys, "argv", ["release.py", command, "--help"]), contextlib.redirect_stdout(
                    io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as stop:
                    release.main()
                self.assertEqual(stop.exception.code, code)

    def test_each_platform_ships_its_launcher_file_licences_and_checksum_list(self):
        assets = validated_assets(self.assets, self.tag)
        self.assertEqual(len(assets), 3 * len(payload.RELEASE_PLATFORMS))
        self.assertEqual(assets, [path for platform in payload.RELEASE_PLATFORMS
                                  for path in self.platform_files(platform)])

    def test_every_released_platform_is_required(self):
        for path in self.platform_files(payload.RELEASE_PLATFORMS[-1]):
            path.unlink()
        with self.refused("Missing release assets"):
            validated_assets(self.assets, self.tag)

    def test_a_stray_file_is_refused(self):
        stem = payload.asset_stem(self.version, payload.RELEASE_PLATFORMS[0])
        for name in (payload.signature_asset(self.version, payload.RELEASE_PLATFORMS[0]),
                     stem + "-setup.exe", stem + "-setup.tar.gz", stem + "-setup.sha256",
                     stem + "-setup-licenses.zip",
                     payload.checksums_asset(self.version, UNRELEASED_PLATFORM),
                     payload.licences_asset(self.version, UNRELEASED_PLATFORM),
                     f"gauntlet-{self.version}-linux-x64.debug"):
            with self.subTest(name=name):
                stray = self.asset(name)
                stray.write_bytes(b"stray")
                with self.refused("Unexpected release assets"):
                    validated_assets(self.assets, self.tag)
                stray.unlink()

    def test_an_alpha_runtime_archive_is_refused_even_when_unlisted(self):
        for name in (f"GauntletDarkLegacy-{self.version}-windows-x64-runtime.zip",
                     f"GauntletDarkLegacy-{self.version}-linux-x64-runtime.zip",
                     "GauntletDarkLegacy-4.0.0-alpha.3-windows-x64-runtime.zip",
                     f"GauntletDarkLegacy-{self.version}-{UNRELEASED_PLATFORM}-runtime.zip",
                     f"gauntletdarklegacy-{self.version}-linux-x64-RUNTIME.ZIP"):
            with self.subTest(name=name):
                runtime = self.asset(name)
                runtime.write_bytes(b"runtime")
                with self.refused("alpha runtime archive"):
                    validated_assets(self.assets, self.tag)
                runtime.unlink()

    def test_an_alpha_runtime_archive_in_a_list_is_refused(self):
        platform = payload.RELEASE_PLATFORMS[0]
        listed = f"{'0' * 64}  {payload.asset_stem(self.version, platform)}-runtime.zip\n"
        self.relist(platform, self.list_text(platform) + listed)
        with self.refused("alpha runtime archive"):
            validated_assets(self.assets, self.tag)

    def test_modified_file_is_rejected(self):
        platform = payload.RELEASE_PLATFORMS[0]
        for path in self.platform_files(platform)[:2]:
            with self.subTest(name=path.name):
                original = path.read_bytes()
                path.write_bytes(original + b"changed")
                with self.refused(f"Invalid release checksum: {re.escape(path.name)}"):
                    validated_assets(self.assets, self.tag)
                path.write_bytes(original)

    def test_duplicate_or_escaping_paths_are_rejected(self):
        platform = payload.RELEASE_PLATFORMS[0]
        original = self.list_text(platform)
        for extra in (original.splitlines()[0], "0" * 64 + "  ../outside.exe"):
            with self.subTest(extra=extra):
                self.relist(platform, original + extra + "\n")
                with self.refused("checksum"):
                    validated_assets(self.assets, self.tag)

    def test_missing_licences_line_is_incomplete(self):
        platform = payload.RELEASE_PLATFORMS[0]
        self.relist(platform, self.list_text(platform).splitlines(keepends=True)[0])
        with self.refused(f"Incomplete {platform} release"):
            validated_assets(self.assets, self.tag)

    def test_a_list_the_launcher_would_refuse_is_refused(self):
        platform = payload.RELEASE_PLATFORMS[0]
        original = self.list_text(platform)
        sha, name = original.splitlines()[0].split("  ")
        rest = "".join(original.splitlines(keepends=True)[1:])
        filler = (64 << 10) - len(original) - 1
        refusal = f"Invalid release checksum list {re.escape(self.list_path(platform).name)}: "
        for label, text, message in (
                ("uppercase digest", f"{sha.upper()}  {name}\n{rest}", "line 1 is not a lowercase"),
                ("one space", f"{sha} {name}\n{rest}", "line 1 is not a lowercase"),
                ("no last line feed", original[:-1], "its last line has no line feed"),
                ("not ASCII", original + f"{sha}  caf\u00e9.zip\n", "not ASCII"),
                ("exactly 64 KiB", original + "0" * filler + "\n", "line 3 is not a lowercase"),
                ("over 64 KiB", original + "0" * (filler + 1) + "\n", "more than 65536 bytes")):
            with self.subTest(label=label):
                self.relist(platform, text)
                with self.refused(refusal + message):
                    validated_assets(self.assets, self.tag)

    def test_an_empty_or_oversized_asset_is_refused(self):
        platform = payload.RELEASE_PLATFORMS[0]
        self.licences_path(platform).write_bytes(b"")
        self.relist(platform)
        with self.refused("holds 0 bytes"):
            validated_assets(self.assets, self.tag)
        self.write_licences(platform)
        self.relist(platform)
        with mock.patch.object(payload, "MAX_SECTION_LEN", 1), self.refused("not 1 byte to 2 GiB"):
            validated_assets(self.assets, self.tag)

    def test_a_tampered_section_or_table_is_refused_by_the_launchers_rule(self):
        for platform in payload.RELEASE_PLATFORMS:
            for rule in ("sectionDigest", "tableHash"):
                with self.subTest(platform=platform, rule=rule):
                    staged = self.launcher(platform)
                    data = bytearray(staged.read_bytes())
                    if rule == "sectionDigest":
                        section = payload.read_sections(staged).sections[0]
                        data[section.offset + section.size // 2] ^= 0xFF
                    else:
                        data[len(data) - payload.TRAILER_LEN - 2] ^= 0xFF
                    staged.write_bytes(bytes(data))
                    self.ship(platform, staged)
                    with self.assertRaises(payload.SectionsError) as caught:
                        validated_assets(self.assets, self.tag)
                    self.assertEqual(caught.exception.rule, rule)
            self.ship(platform, self.launcher(platform))

    def test_a_runtime_of_another_version_platform_or_game_disagrees(self):
        for platform in payload.RELEASE_PLATFORMS:
            other = OTHER_PLATFORM[platform]
            for label, runtime in (("version", {"version": f"{self.version}.1"}),
                                   ("platform", {"built_for": other}),
                                   ("executable", {"executable": EXECUTABLES[other]})):
                with self.subTest(platform=platform, field=label):
                    self.ship(platform, self.launcher(platform, **runtime))
                    with self.refused(f"disagrees with the {platform} release"):
                        validated_assets(self.assets, self.tag)
            self.ship(platform, self.launcher(platform))

    def test_each_launcher_file_carries_the_sections_its_platforms_table_names(self):
        forms = {payload.WINDOWS_PLATFORM: [payload.RUNTIME_SECTION],
                 payload.LINUX_PLATFORM: [payload.WINDOW_BUNDLE_SECTION, payload.RUNTIME_SECTION]}
        for platform, own in forms.items():
            with self.subTest(platform=platform):
                staged = self.launcher(platform)
                found = payload.read_sections(staged)
                self.assertEqual([section.name for section in found.sections], own)
                other_form = {payload.WINDOWS_PLATFORM: (payload.WINDOW_SECTION,
                                                         payload.RUNTIME_SECTION),
                              payload.LINUX_PLATFORM: forms[payload.WINDOWS_PLATFORM]}[platform]
                with mock.patch.object(launcher_file, "sections_for",
                                       return_value=tuple(other_form)):
                    other = self.launcher(platform)
                self.ship(platform, other)
                with self.refused(f"disagrees with the {platform} release: .*"
                                  + re.escape(f"not {own}")):
                    validated_assets(self.assets, self.tag)
                self.ship(platform, staged)
        self.assertEqual(len(validated_assets(self.assets, self.tag)),
                         3 * len(payload.RELEASE_PLATFORMS))

    def test_the_linux_window_that_needs_the_systems_webkit_no_longer_publishes(self):
        work = Path(tempfile.mkdtemp(prefix="system form ", dir=self.root))
        window, headless = work / "window", work / "headless"
        for source in (window, headless):
            source.write_bytes(PROGRAMS[payload.LINUX_PLATFORM])
        system_form = work / "launcher"
        launcher_file.assemble(payload.LINUX_PLATFORM, window, headless,
                               self.runtime(payload.LINUX_PLATFORM), system_form)
        self.ship(payload.LINUX_PLATFORM, system_form)
        with self.refused(re.escape("['launcher', 'runtime.zip'], not ['window.zip', 'runtime.zip']")):
            validated_assets(self.assets, self.tag)
        self.ship(payload.LINUX_PLATFORM, self.launcher(payload.LINUX_PLATFORM))
        self.assertEqual(len(validated_assets(self.assets, self.tag)),
                         3 * len(payload.RELEASE_PLATFORMS))

    def test_the_interim_linux_form_no_longer_publishes(self):
        work = Path(tempfile.mkdtemp(prefix="interim ", dir=self.root))
        window = work / "window"
        window.write_bytes(PROGRAMS[payload.LINUX_PLATFORM])
        interim = work / "launcher"
        payload.append_sections(window, interim, [(payload.RUNTIME_SECTION,
                                                   self.runtime(payload.LINUX_PLATFORM))])
        self.ship(payload.LINUX_PLATFORM, interim)
        with self.refused("disagrees with the linux-x64 release: .*"
                          + re.escape("['runtime.zip'], not ['window.zip', 'runtime.zip']")):
            validated_assets(self.assets, self.tag)
        self.ship(payload.LINUX_PLATFORM, self.launcher(payload.LINUX_PLATFORM))
        self.assertEqual(len(validated_assets(self.assets, self.tag)),
                         3 * len(payload.RELEASE_PLATFORMS))

    def test_a_linux_program_as_the_windows_launcher_is_refused(self):
        self.require_platform(payload.WINDOWS_PLATFORM)
        self.ship(payload.WINDOWS_PLATFORM,
                  self.launcher(payload.WINDOWS_PLATFORM, program=PROGRAMS[payload.LINUX_PLATFORM]))
        with self.refused("is not a windows-x64 program"):
            validated_assets(self.assets, self.tag)

    def test_a_windows_program_in_the_linux_archive_is_refused(self):
        self.require_platform(payload.LINUX_PLATFORM)
        self.ship(payload.LINUX_PLATFORM,
                  self.launcher(payload.LINUX_PLATFORM, program=PROGRAMS[payload.WINDOWS_PLATFORM]))
        with self.refused("is not a linux-x64 program"):
            validated_assets(self.assets, self.tag)

    def test_the_linux_archive_holds_one_regular_launcher_file(self):
        self.require_platform(payload.LINUX_PLATFORM)
        program = self.launcher(payload.LINUX_PLATFORM).read_bytes()
        name = payload.linux_member(self.version)
        for label, members in (
                ("two members", [tar_member(name, program), tar_member("README.txt", b"readme")]),
                ("another name", [tar_member(f"./{name}", program)]),
                ("a symbolic link", [tar_member(name, kind=tarfile.SYMTYPE, link="/bin/sh")]),
                ("a folder", [tar_member(name, kind=tarfile.DIRTYPE)]),
                ("an empty file", [tar_member(name)]),
                ("not executable", [tar_member(name, program, mode=0o644)]),
                ("set user ID", [tar_member(name, program, mode=0o4755)])):
            with self.subTest(label=label):
                self.ship_tar(members)
                with self.refused("must hold one regular file"):
                    validated_assets(self.assets, self.tag)
        self.ship_tar([tar_member(name, program)])
        self.assertEqual(len(validated_assets(self.assets, self.tag)), 3 * len(payload.RELEASE_PLATFORMS))


if __name__ == "__main__":
    unittest.main()
