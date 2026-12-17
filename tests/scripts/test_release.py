from pathlib import Path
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
from release import build_release, check_frozen_installer, dependency_notices, installer_notices, make_payload, networking_notices, project_notices, public_runtime_files
import release
from release_fixtures import fake_compiler, write_release_cache


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl release tests ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.tag = "v0.1.0-alpha.1"
        for name, content in {"gauntlet.exe": b"runtime", "VERSION": self.tag[1:].encode(),
                              "portable.flag": b"", "data/config.json": b"{}"}.items():
            source = self.root / "inputs" / "windows-x64" / name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(content)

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
