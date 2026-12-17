"""Publication refuses partial, tampered or unexpected release inventories."""

from pathlib import Path
import os
import json
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from types import SimpleNamespace
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "release"))
from installer.install import retry_locked
from publish_release import RETAINED_RELEASES, changelog, check_publication, main as publish_main, publication_is_prerelease, prune_releases, require_green_ci, require_new_version, retired_releases, validated_assets
from release import build_release, check_frozen_installer, dependency_notices, digest, installer_notices, make_payload, networking_notices, project_notices, public_runtime_files
from installer.releases import runtime_name
import release
from release_fixtures import fake_compiler, write_release_cache


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl release tests ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.tag = "v0.1.0-alpha.1"
        patcher = mock.patch("publish_release.ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.notes = "# 0.1.0-alpha.1\n\n## Added\n\n## Fixed\n\n- A reviewed gameplay fix.\n"
        self.notes_path = self.root / "docs/changelog/0.1.0-alpha.1.md"
        self.notes_path.parent.mkdir(parents=True)
        self.notes_path.write_text(self.notes, encoding="utf-8")
        self.packages = []
        for platform, extension in (("windows-x64", ".exe"), ("linux-x64", ".tar.gz")):
            stem = f"GauntletDarkLegacy-{self.tag[1:]}-{platform}-setup"
            paths = [self.root / (stem + extension), self.root / (stem + "-licenses.zip"),
                     self.root / runtime_name(self.tag[1:], platform)]
            for path in paths:
                path.write_bytes(b"synthetic release")
            paths[-1].unlink()
            executable = "gauntlet.exe" if platform == "windows-x64" else "gauntlet"
            files = []
            for name, content in {executable: b"runtime", "VERSION": self.tag[1:].encode(),
                                  "portable.flag": b"", "data/config.json": b"{}"}.items():
                source = self.root / "inputs" / platform / name
                source.parent.mkdir(parents=True, exist_ok=True)
                source.write_bytes(content)
                files.append((source, name))
            make_payload(paths[-1], files, self.tag[1:], "test", platform, executable)
            checksum = self.root / (stem + ".sha256")
            checksum.write_text("".join(f"{digest(path)}  {path.name}\n" for path in paths), encoding="ascii")
            self.packages.append((paths, checksum))

    def test_changelog_is_required_and_has_the_matching_version(self):
        self.assertEqual(changelog(self.tag), self.notes.strip())
        for invalid in ("", "# 0.1.0-alpha.1\n\n", "# 0.1.0-alpha.2\n\nWrong version."):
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
                self.notes_path.write_text(f"# {self.tag[1:]}\n\n{body}\n", encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "Added.*Fixed"):
                    changelog(self.tag)

    def test_public_runtime_keeps_lz4_notice_and_excludes_untracked_data(self):
        names = ("gauntlet.exe", "data/config.json", "data/text/en.json",
                 "data/licenses/lz4.txt", "data/private.json", "data/texture.ngc")
        planned = [(self.root / name, Path(name)) for name in names]
        files = public_runtime_files(planned, set(names[1:4]))
        self.assertEqual([name for _, name in files], [
            "gauntlet.exe", "data/config.json", "data/text/en.json", "licenses/lz4.txt"])
        self.assertEqual(files[-1][0], self.root / "data/licenses/lz4.txt")

    def test_public_runtime_keeps_native_music_dependency_notices(self):
        names = [f"data/licenses/{name}.txt" for name in ("amuse", "fmt", "boost-nowide")]
        planned = [(self.root / name, Path(name)) for name in names]
        self.assertEqual(
            public_runtime_files(planned, set(names)),
            [(self.root / name, name.removeprefix("data/")) for name in names])

    def test_dependency_notices_use_configured_triplet_and_install_directory(self):
        binary = self.root / "build"
        binary.mkdir()
        installed = self.root / "custom vcpkg installed"
        old = installed / "x64-windows/share/old-dependency/copyright"
        old.parent.mkdir(parents=True)
        old.write_text("Old dynamic inventory", encoding="utf-8")
        for triplet in ("x64-windows-static", "x64-linux"):
            with self.subTest(triplet=triplet):
                notice = installed / triplet / "share/glfw3/copyright"
                notice.parent.mkdir(parents=True)
                notice.write_text("Configured dependency notice", encoding="utf-8")
                for triplet_type in ("STRING", "UNINITIALIZED"):
                    for installed_type in ("PATH", "UNINITIALIZED"):
                        with self.subTest(triplet_type=triplet_type, installed_type=installed_type):
                            (binary / "CMakeCache.txt").write_text(
                                f"VCPKG_TARGET_TRIPLET:{triplet_type}={triplet}\n"
                                f"VCPKG_INSTALLED_DIR:{installed_type}={installed}\n", encoding="utf-8")
                            self.assertEqual(dependency_notices(binary), [(notice, "licenses/vcpkg/glfw3.txt")])
        self.assertEqual(old.read_text(encoding="utf-8"), "Old dynamic inventory")

    def test_dependency_notices_use_build_local_default_install_directory(self):
        binary = self.root / "build"
        notice = binary / "vcpkg_installed/x64-windows/share/glfw3/copyright"
        notice.parent.mkdir(parents=True)
        notice.write_text("Dynamic development notice", encoding="utf-8")
        (binary / "CMakeCache.txt").write_text(
            "VCPKG_TARGET_TRIPLET:STRING=x64-windows\n", encoding="utf-8")
        self.assertEqual(dependency_notices(binary), [(notice, "licenses/vcpkg/glfw3.txt")])

    def test_dependency_notices_never_fall_back_to_neighboring_triplet(self):
        binary = self.root / "build"
        notice = binary / "vcpkg_installed/x64-windows/share/glfw3/copyright"
        notice.parent.mkdir(parents=True)
        notice.write_text("Stale dynamic notice", encoding="utf-8")
        cache = binary / "CMakeCache.txt"
        for triplet in ("", "../x64-windows", "x64-windows/../x64-windows", "x64 windows"):
            with self.subTest(triplet=triplet):
                cache.write_text(f"VCPKG_TARGET_TRIPLET:STRING={triplet}\n", encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "Missing or invalid configured"):
                    dependency_notices(binary)
        cache.write_text("VCPKG_TARGET_TRIPLET:STRING=x64-windows-static\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Missing vcpkg license inventory"):
            dependency_notices(binary)
        cache.unlink()
        with self.assertRaisesRegex(ValueError, "Missing or invalid configured"):
            dependency_notices(binary)

    def test_release_reconfigures_dedicated_cache_fresh_before_building(self):
        args = SimpleNamespace(output=self.root / "publication", allow_dirty=False)
        with mock.patch("release.ROOT", self.root), mock.patch("release.platform.machine", return_value="AMD64"), mock.patch(
                "release.sys.platform", "win32"), mock.patch("release.devenv.WINDOWS", True), mock.patch(
                "release.version", return_value=self.tag[1:]), mock.patch(
                "release.subprocess.check_output", side_effect=["commit\n", ""]), mock.patch(
                "release.devenv.release_preset", return_value="windows-ninja-release"), mock.patch(
                "release.devenv.run", side_effect=RuntimeError("stop before configure")) as run:
            with self.assertRaisesRegex(RuntimeError, "stop before configure"):
                build_release(args)
        run.assert_called_once()
        command = run.call_args.args[0]
        self.assertEqual(command[:4], ["cmake", "--preset", "windows-ninja-release", "--fresh"])
        self.assertEqual(command[command.index("-B") + 1], str(self.root / "build/release-windows-x64"))

    def test_release_configures_every_release_entry_on_each_system(self):
        common = ["-DGDL_ENABLE_NETPLAY=ON", "-DGDL_EMBED_DISC_ICON=OFF",
                  "-DGDL_ENABLE_VULKAN_VALIDATION=OFF", "-DGDL_ASSET_DIR=", "-DGDL_UNPACKED_DIR=",
                  f"-DGDL_DATA_DIR={self.root / 'data'}",
                  "-DGDL_TEST_DISCOVERY_FILTER=~[gpu]~[assets]~[unpacked]"]
        for windows, preset, system, extra in (
                (True, "windows-ninja-release", "win32", []),
                (False, "linux-ninja-release", "linux", ["-DCMAKE_BUILD_RPATH_USE_ORIGIN=ON"])):
            args = SimpleNamespace(output=self.root / "publication", allow_dirty=False)
            with self.subTest(system=system), mock.patch("release.ROOT", self.root), mock.patch(
                    "release.platform.machine", return_value="x86_64"), mock.patch(
                    "release.sys.platform", system), mock.patch("release.devenv.WINDOWS", windows), mock.patch(
                    "release.version", return_value=self.tag[1:]), mock.patch(
                    "release.subprocess.check_output", side_effect=["commit\n", ""]), mock.patch(
                    "release.devenv.release_preset", return_value=preset), mock.patch(
                    "release.devenv.run", side_effect=RuntimeError("stop before configure")) as run:
                with self.assertRaisesRegex(RuntimeError, "stop before configure"):
                    build_release(args)
            binary = self.root / "build" / f"release-{'windows' if windows else 'linux'}-x64"
            self.assertEqual(run.call_args.args[0], ["cmake", "--preset", preset, "--fresh", "-B",
                                                     str(binary), *common, *extra])

    def test_presets_inherit_cache_variables_as_cmake_reads_them(self):
        presets = {"configurePresets": [
            {"name": "base", "cacheVariables": {"SHARED": "base", "DROPPED": "set"}},
            {"name": "other", "cacheVariables": {"SHARED": "other", "OTHER": "yes"}},
            {"name": "child", "inherits": ["other", "base"],
             "cacheVariables": {"OWN": {"type": "BOOL", "value": "ON"}, "DROPPED": None}},
            {"name": "grandchild", "inherits": "child", "cacheVariables": {"OTHER": "no"}}]}
        (self.root / "CMakePresets.json").write_text(json.dumps(presets), encoding="utf-8")
        with mock.patch("release.ROOT", self.root):
            self.assertEqual(release.preset_cache_variables("grandchild"),
                             {"SHARED": "other", "OTHER": "no", "OWN": "ON"})

    def configured(self, binary, compilers):
        """Whether `binary` counts as configured where a PATH holding `compilers` finds programs."""
        with mock.patch("release.devenv.WINDOWS", True), mock.patch(
                "release.devenv.release_preset", return_value="windows-ninja-release"), mock.patch(
                "release.devenv.environment", return_value={"PATH": str(compilers)}):
            return release.configured(binary)

    def test_a_folder_counts_as_configured_only_with_every_release_entry(self):
        binary = self.root / "build" / "release-windows-x64"
        compiler = fake_compiler(self.root / "msvc")
        self.assertFalse(self.configured(binary, compiler.parent))
        write_release_cache(binary, compiler)
        self.assertTrue(self.configured(binary, compiler.parent))
        for changes in ({"GDL_EMBED_DISC_ICON": "ON"}, {"GDL_ENABLE_NETPLAY": "OFF"},
                        {"GDL_ASSET_DIR": "W:/disc/Gauntlet"}, {"GDL_ASSET_DIR": None},
                        {"GDL_DATA_DIR": (self.root / "data").as_posix()},
                        {"GDL_TEST_DISCOVERY_FILTER": "~[gpu]"},
                        {"VCPKG_TARGET_TRIPLET": "x64-windows"},
                        {"CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreadedDLL"},
                        {"CMAKE_BUILD_TYPE": "Debug"}):
            with self.subTest(changes=changes):
                write_release_cache(binary, compiler, **changes)
                self.assertFalse(self.configured(binary, compiler.parent))

    def test_a_folder_whose_configure_failed_is_not_configured(self):
        binary = self.root / "build" / "release-windows-x64"
        compiler = fake_compiler(self.root / "msvc")
        write_release_cache(binary, compiler, build_file=False)
        self.assertFalse(self.configured(binary, compiler.parent))
        write_release_cache(binary, compiler)
        self.assertTrue(self.configured(binary, compiler.parent))

    def test_a_folder_with_another_option_changed_from_its_default_is_not_configured(self):
        binary = self.root / "build" / "release-windows-x64"
        compiler = fake_compiler(self.root / "msvc")
        for changes in ({"GDL_LEGENDS_AUDIO": "OFF"}, {"GDL_LEGENDS_AUDIO": None},
                        {"GDL_BUILD_TESTS": "OFF"}):
            with self.subTest(changes=changes):
                write_release_cache(binary, compiler, **changes)
                self.assertFalse(self.configured(binary, compiler.parent))

    def test_a_folder_whose_compiler_was_removed_or_replaced_is_not_configured(self):
        binary = self.root / "build" / "release-windows-x64"
        older = fake_compiler(self.root / "msvc" / "14.37")
        newer = fake_compiler(self.root / "msvc" / "14.44")
        write_release_cache(binary, older)
        self.assertTrue(self.configured(binary, older.parent))
        self.assertFalse(self.configured(binary, newer.parent))
        older.unlink()
        self.assertFalse(self.configured(binary, older.parent))
        gone = (self.root / "gone" / "rc.exe").as_posix()
        write_release_cache(binary, older, CMAKE_RC_COMPILER=gone)
        fake_compiler(older.parent)
        self.assertFalse(self.configured(binary, older.parent))

    def test_every_option_the_project_declares_has_its_default_read(self):
        text = (release.ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        defaults = release.option_defaults()
        self.assertEqual(len(defaults), len(re.findall(r"\boption\(\s*GDL_", text)))
        self.assertEqual((defaults["GDL_LEGENDS_AUDIO"], defaults["GDL_BUILD_TESTS"]), ("ON", "ON"))

    def test_project_license_and_attribution_ship_verbatim_in_payload(self):
        root = Path(__file__).resolve().parents[2]
        notices = project_notices(root)
        self.assertEqual([name for _, name in notices], ["licenses/project.txt"])
        license_text = (root / "LICENSE").read_text(encoding="utf-8")
        self.assertIn("GNU GENERAL PUBLIC LICENSE", license_text)
        self.assertIn("Version 3, 29 June 2007", license_text)
        self.assertIn("sabishii-bit", license_text)
        self.assertIn("GPL-3.0-only", license_text)
        self.assertEqual(json.loads((root / "vcpkg.json").read_text())["license"], "GPL-3.0-only")
        self.assertIn('license = "GPL-3.0-only"', (root / "src/engine/net/iroh/Cargo.toml").read_text())
        source = self.root / "inputs/windows-x64"
        files = [(source / name, name) for name in ("gauntlet.exe", "VERSION", "portable.flag", "data/config.json")]
        payload = self.root / "licensed-runtime.zip"
        make_payload(payload, files + notices, self.tag[1:], "test", "windows-x64", "gauntlet.exe")
        with zipfile.ZipFile(payload) as archive:
            for path, destination in notices:
                self.assertEqual(archive.read(destination), path.read_bytes())

    def test_missing_or_empty_project_notice_blocks_packaging(self):
        for name in ("LICENSE",):
            for content in (None, " \n"):
                with self.subTest(name=name, content=content):
                    for filename in ("LICENSE",):
                        (self.root / filename).write_text("Fixture notice", encoding="utf-8")
                    path = self.root / name
                    if content is None:
                        path.unlink()
                    else:
                        path.write_text(content, encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, f"Missing project notice: {name}"):
                        project_notices(self.root)

    def test_public_runtime_rejects_unreviewed_tracked_media_and_notices(self):
        for name in ("data/texture.ngc", "data/texture.png", "data/audio.wav", "data/licenses/unknown.txt"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Unexpected public data input"):
                public_runtime_files([(self.root / name, Path(name))], {name})

    def test_checked_in_data_matches_the_public_release_allowlist(self):
        root = Path(__file__).resolve().parents[2]
        tracked = subprocess.check_output(["git", "ls-files", "data"], cwd=root, text=True).splitlines()
        self.assertIn("data/licenses/lz4.txt", tracked)
        files = public_runtime_files([(root / name, Path(name)) for name in tracked], set(tracked))
        self.assertIn("licenses/lz4.txt", [name for _, name in files])
        for tag in ("main", "0.1.0-alpha.1", "v../../outside", "v1.0.0/../../outside"):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                changelog(tag)

    def test_current_version_has_a_changelog(self):
        root = Path(__file__).resolve().parents[2]
        tag = "v" + (root / "VERSION").read_text(encoding="utf-8").strip()
        with mock.patch("publish_release.ROOT", root):
            self.assertTrue(changelog(tag).startswith(f"# {tag[1:]}\n"))

    def test_all_checked_in_changelogs_follow_the_same_structure(self):
        root = Path(__file__).resolve().parents[2]
        with mock.patch("publish_release.ROOT", root):
            for path in (root / "docs/changelog").glob("*.md"):
                with self.subTest(version=path.stem):
                    self.assertTrue(changelog(f"v{path.stem}").startswith(f"# {path.stem}\n"))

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

    def test_version_must_increase_without_reusing_a_published_or_draft_release(self):
        for candidate, existing in (
                ("v0.1.0-alpha.2", "v0.1.0-alpha.2"),
                ("v0.1.0-alpha.1", "v0.1.0-alpha.2"),
                ("v0.1.0-alpha.3", "v0.2.0-alpha.1")):
            with self.subTest(candidate=candidate, existing=existing), self.assertRaises(ValueError):
                require_new_version(candidate, [existing])
        require_new_version("v0.1.0-alpha.10", ["v0.1.0-alpha.9"])
        require_new_version("v0.2.0-alpha.1", ["v0.1.0-alpha.99"])
        require_new_version(self.tag, [])
        for candidate, existing in (("v1.0.0-beta.1", "v1.0.0-alpha.99"),
                                    ("v1.0.0-rc.1", "v1.0.0-beta.9"),
                                    ("v1.0.0", "v1.0.0-rc.1"),
                                    ("v1.0.1", "v1.0.0"),
                                    ("v1.1.0-alpha.1", "v1.0.1")):
            with self.subTest(candidate=candidate):
                require_new_version(candidate, [existing])
                with self.assertRaises(ValueError):
                    require_new_version(existing, [candidate])
        with self.assertRaises(ValueError):
            require_new_version("v1.0.0+build.2", ["v1.0.0+build.1"])

    def test_manual_and_branch_runs_cannot_publish(self):
        for event, ref in (("workflow_dispatch", "refs/heads/main"),
                           ("workflow_dispatch", f"refs/tags/{self.tag}"),
                           ("push", "refs/heads/main"),
                           ("push", "refs/tags/v0.1.0-alpha.2")):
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
        def answer(command, **_):
            if "workflows/ci.yml" in command[2]:
                return "completed\tsuccess\n"
            if "tag_name, (.draft" in command[-1]:
                return "v0.1.0-alpha.1\tfalse\n"
            return ""
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag, "GITHUB_SHA": "abc123"}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output", side_effect=answer) as query, mock.patch(
                "publish_release.subprocess.run") as publish, mock.patch(
                "publish_release.ROOT", self.root):
            self.assertEqual(check_publication(), self.tag)
            self.assertIn("--paginate", query.call_args_list[0].args[0])
            self.assertIn("head_sha=abc123", query.call_args.args[0][2])
            publish_main(["--check"])
            publish.assert_not_called()
            with mock.patch("publish_release.validated_assets", return_value=[self.root / "setup.exe"]):
                def inspect_notes(command, **kwargs):
                    notes = Path(command[command.index("--notes-file") + 1]).read_text(encoding="utf-8")
                    self.assertEqual(notes, self.notes)
                    self.assertNotIn("## Installation and updates", notes)
                    self.assertNotIn("--generate-notes", command)
                publish.side_effect = inspect_notes
                publish_main([])
            publish.assert_called_once() # one release up: nothing to retire
            command = publish.call_args.args[0]
            self.assertEqual(command[:4], ["gh", "release", "create", self.tag])
            self.assertIn("--verify-tag", command)
            self.assertNotIn("--clobber", command)

    def test_only_the_newest_ten_versions_stay_published(self):
        rows = [(f"v1.{minor}.0-alpha.3", False) for minor in range(12)]
        rows += [("v0.9.0", False), ("v2.0.0-alpha.1", True), ("nightly", False)]
        retired = retired_releases(rows)
        self.assertEqual(RETAINED_RELEASES, 10)
        # The twelve alphas and the stable 0.9.0 are thirteen versions: the three oldest go,
        # oldest last; the draft is neither counted nor deleted and a tag with no version stays.
        self.assertEqual(retired, ["v1.1.0-alpha.3", "v1.0.0-alpha.3", "v0.9.0"])
        self.assertEqual(retired_releases(rows, keep=13), [])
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
        # A run still going is polled; success releases, anything else refuses.
        naps = []
        with mock.patch("publish_release.subprocess.check_output",
                        side_effect=["in_progress\t\n", "completed\tsuccess\n"]):
            require_green_ci("abc", wait_minutes=5, poll_seconds=7, sleep=naps.append)
        self.assertEqual(naps, [7])
        for rows, message in (("completed\tfailure\n", "concluded 'failure'"),
                              ("completed\tcancelled\n", "concluded 'cancelled'"),
                              ("", "No CI run")):
            with self.subTest(rows=rows), mock.patch(
                    "publish_release.subprocess.check_output", return_value=rows):
                with self.assertRaisesRegex(ValueError, message):
                    require_green_ci("abc", sleep=naps.append)
        with mock.patch("publish_release.subprocess.check_output", return_value="queued\t\n"), \
                mock.patch("publish_release.time.monotonic", side_effect=[0, 0, 10000]):
            with self.assertRaisesRegex(ValueError, "still 'queued'"):
                require_green_ci("abc", wait_minutes=1, sleep=naps.append)
        with mock.patch("publish_release.subprocess.check_output", return_value="completed\tsuccess\n"):
            require_green_ci("abc", sleep=naps.append)

    def test_red_ci_blocks_the_release_before_any_build(self):
        def answer(command, **_):
            return "completed\tfailure\n" if "workflows/ci.yml" in command[2] else ""
        with mock.patch.dict(os.environ, {
                "GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                "RELEASE_TAG": self.tag, "GITHUB_SHA": "abc123"}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output", side_effect=answer), mock.patch(
                "publish_release.subprocess.run") as publish:
            with self.assertRaisesRegex(ValueError, "green run"):
                publish_main(["--check"])
            publish.assert_not_called()

    def test_publication_classifies_stable_and_prerelease_from_semver(self):
        for tag, prerelease in (("v1.0.0-alpha.1", True), ("v1.0.0-beta.1", True),
                                ("v1.0.0-rc.1", True), ("v1.0.0", False),
                                ("v1.0.0+build-tag", False)):
            (self.notes_path.parent / f"{tag[1:]}.md").write_text(
                f"# {tag[1:]}\n\n## Added\n\n## Fixed\n\n- Reviewed changes.\n", encoding="utf-8")
            with self.subTest(tag=tag), mock.patch("publish_release.check_publication", return_value=tag), mock.patch(
                    "publish_release.validated_assets", return_value=[self.root / "setup.exe"]), mock.patch(
                    "publish_release.subprocess.check_output", return_value=f"{tag}\tfalse\n"), mock.patch(
                    "publish_release.subprocess.run") as publish:
                publish_main([])
                publish.assert_called_once()
                command = publish.call_args.args[0]
                self.assertEqual(command[:4], ["gh", "release", "create", tag])
                self.assertEqual("--prerelease" in command, prerelease)
                self.assertNotIn("--clobber", command)

    def test_release_workflow_has_no_branch_push_and_serializes_all_versions(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/release.yml").read_text()
        triggers = workflow.split("permissions:", 1)[0]
        self.assertIn("tags: ['v*']", triggers)
        self.assertNotIn("branches:", triggers)
        self.assertIn("group: release\n  cancel-in-progress: false", workflow)
        self.assertIn("needs: preflight", workflow)
        publication = workflow.split("  publish:", 1)[1]
        self.assertIn("if: github.event_name == 'push' && startsWith(github.ref, 'refs/tags/')", publication)
        self.assertIn("needs: installers", publication)

    def test_alpha_version_can_be_published_as_full_latest_release(self):
        policy = self.notes_path.with_suffix(".release.json")
        policy.write_text(json.dumps({"version": self.tag[1:], "prerelease": False}), encoding="utf-8")
        with mock.patch("publish_release.check_publication", return_value=self.tag), mock.patch(
                "publish_release.validated_assets", return_value=[self.root / "setup.exe"]), mock.patch(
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
                      {"version": self.tag[1:], "prerelease": "false"},
                      {"version": self.tag[1:], "prerelease": 0}, []):
            with self.subTest(value=value):
                policy.write_text(json.dumps(value), encoding="utf-8")
                with self.assertRaises(ValueError):
                    publication_is_prerelease(self.tag)

    def test_both_platforms_are_required(self):
        self.assertEqual(len(validated_assets(self.root, self.tag)), 8)
        self.packages[1][1].unlink()
        with self.assertRaises(FileNotFoundError):
            validated_assets(self.root, self.tag)

    def test_manual_rebuild_can_select_source_without_bypassing_publication_guard(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/release.yml").read_text()
        inputs = workflow.split("  workflow_dispatch:", 1)[1].split("permissions:", 1)[0]
        self.assertIn("source_ref:", inputs)
        self.assertIn("required: false", inputs)
        installers = workflow.split("  installers:", 1)[1].split("  publish:", 1)[0]
        self.assertIn("ref: ${{ inputs.source_ref || github.ref }}", installers)
        publication = workflow.split("  publish:", 1)[1]
        self.assertIn("if: github.event_name == 'push' && startsWith(github.ref, 'refs/tags/')", publication)
        self.assertNotIn("inputs.source_ref", publication)

    def test_linux_frozen_wizard_checks_real_x11_plugin_as_well_as_offscreen(self):
        with mock.patch("release.devenv.WINDOWS", False), mock.patch(
                "release.freezer_environment", side_effect=lambda: {}), mock.patch("release.subprocess.run") as run:
            check_frozen_installer(self.root / "setup", self.root)
        self.assertEqual(run.call_count, 3)
        self.assertEqual(run.call_args_list[1].kwargs["env"]["QT_QPA_PLATFORM"], "offscreen")
        self.assertEqual(run.call_args_list[2].args[0][:2], ["xvfb-run", "-a"])
        self.assertEqual(run.call_args_list[2].kwargs["env"]["QT_QPA_PLATFORM"], "xcb")

    def test_windows_frozen_checks_do_not_require_xvfb(self):
        with mock.patch("release.devenv.WINDOWS", True), mock.patch(
                "release.freezer_environment", side_effect=lambda: {}), mock.patch("release.subprocess.run") as run:
            check_frozen_installer(self.root / "setup.exe", self.root)
        self.assertEqual(run.call_count, 2)
        self.assertNotIn("QT_QPA_PLATFORM", run.call_args_list[0].kwargs["env"])

    def test_frozen_desktop_failure_blocks_packaging(self):
        import subprocess
        with mock.patch("release.devenv.WINDOWS", False), mock.patch(
                "release.freezer_environment", side_effect=lambda: {}), mock.patch(
                "release.subprocess.run", side_effect=[None, None, subprocess.CalledProcessError(1, "xvfb-run")]):
            with self.assertRaisesRegex(RuntimeError, "wizard-x11"):
                check_frozen_installer(self.root / "setup", self.root)

    def test_modified_binary_is_rejected(self):
        self.packages[0][0][0].write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "checksum"):
            validated_assets(self.root, self.tag)

    def test_duplicate_or_escaping_paths_are_rejected(self):
        checksum = self.packages[0][1]
        original = checksum.read_text(encoding="ascii")
        for extra in (original.splitlines()[0], "0" * 64 + "  ../outside.exe"):
            with self.subTest(extra=extra):
                checksum.write_text(original + extra + "\n", encoding="ascii")
                with self.assertRaisesRegex(ValueError, "checksum"):
                    validated_assets(self.root, self.tag)

    def test_missing_license_archive_is_rejected(self):
        checksum = self.packages[0][1]
        checksum.write_text(checksum.read_text(encoding="ascii").splitlines()[0] + "\n", encoding="ascii")
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            validated_assets(self.root, self.tag)

    def test_update_archive_is_required_and_must_match_its_release(self):
        paths, checksum = self.packages[0]
        original_checksum = checksum.read_text(encoding="ascii")
        checksum.write_text("\n".join(original_checksum.splitlines()[:2]) + "\n", encoding="ascii")
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            validated_assets(self.root, self.tag)
        with zipfile.ZipFile(paths[-1]) as archive:
            contents = {name: archive.read(name) for name in archive.namelist()}
        metadata = json.loads(contents["build-info.json"])
        metadata["version"] = "0.1.0-alpha.99"
        contents["build-info.json"] = json.dumps(metadata).encode()
        with zipfile.ZipFile(paths[-1], "w") as archive:
            for name, content in contents.items():
                archive.writestr(name, content)
        checksum.write_text("".join(f"{digest(path)}  {path.name}\n" for path in paths), encoding="ascii")
        with self.assertRaisesRegex(ValueError, "disagrees"):
            validated_assets(self.root, self.tag)

    def test_windows_transient_file_lock_is_retried(self):
        operation = mock.Mock(side_effect=[PermissionError("scanner"), 42])
        with mock.patch("installer.install.os.name", "nt"), mock.patch("installer.install.time.sleep") as sleep:
            self.assertEqual(retry_locked(operation), 42)
        self.assertEqual(operation.call_count, 2)
        sleep.assert_called_once_with(0.2)

    def test_windows_file_lock_retry_is_bounded(self):
        operation = mock.Mock(side_effect=PermissionError("permanent"))
        with mock.patch("installer.install.os.name", "nt"), mock.patch(
                "installer.install.time.monotonic", side_effect=[0, 9]):
            with self.assertRaises(PermissionError):
                retry_locked(operation)
        operation.assert_called_once()

    def test_linux_qt_wheels_use_matching_upstream_notices(self):
        notice = self.root / "LICENSE.txt"
        notice.write_text("fixture notice", encoding="utf-8")
        empty = mock.Mock(files=[])
        freezer = mock.Mock(files=[Path("LICENSE.txt")])
        freezer.locate_file.return_value = notice
        with mock.patch("release.importlib.metadata.distribution", side_effect=[empty, empty, freezer]), mock.patch(
                "release.importlib.metadata.version", return_value="6.11.2"), mock.patch(
                "release.upstream_license", return_value=(notice, "licenses/upstream.txt")) as upstream:
            files = installer_notices(self.root)
        self.assertEqual(len(files), 11)
        self.assertEqual(upstream.call_count, 10)
        for call in upstream.call_args_list:
            self.assertEqual(call.args[2], "6.11.2")
        self.assertTrue(any(call.args[3] == "LGPL-3.0-only.txt" for call in upstream.call_args_list))

    def test_missing_freezer_notice_still_fails(self):
        with mock.patch("release.importlib.metadata.distribution", return_value=mock.Mock(files=[])):
            with self.assertRaisesRegex(ValueError, "PyInstaller"):
                installer_notices(self.root)


    def test_networking_notices_require_locked_target_graph_and_nonempty_output(self):
        for windows, target in ((True, "x86_64-pc-windows-msvc"),
                                (False, "x86_64-unknown-linux-gnu")):
            with self.subTest(windows=windows), mock.patch("release.devenv.WINDOWS", windows), mock.patch(
                    "release.devenv.environment", return_value={}), mock.patch(
                    "release.subprocess.run") as run:
                def generate(command, **kwargs):
                    self.assertIn("--locked", command)
                    self.assertIn("--fail", command)
                    self.assertEqual(command[command.index("--target") + 1], target)
                    Path(command[command.index("--output-file") + 1]).write_text("Notice\n" * 200)
                run.side_effect = generate
                self.assertEqual(networking_notices(self.root), [(self.root / "rust.txt", "licenses/rust.txt")])
                (self.root / "rust.txt").unlink()
                run.side_effect = None
                with self.assertRaisesRegex(ValueError, "Missing networking"):
                    networking_notices(self.root)


if __name__ == "__main__":
    unittest.main()
