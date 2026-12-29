from pathlib import Path
import contextlib
import errno
import hashlib
import io
import json
import os
import re
import stat
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock
from types import SimpleNamespace
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "release"))
from release import build_release, dependency_notices, make_payload, networking_notices, project_notices, public_runtime_files, validate_tag, version
import release
import elf_imports
import launcher
import launcher_file
import payload
from release_fixtures import fake_compiler, write_release_cache

ROOT = Path(__file__).resolve().parents[2]
SECTIONS_VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                              .read_text(encoding="utf-8"))
PROGRAMS = {payload.WINDOWS_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["pe"]),
            payload.LINUX_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["elf"])}
ELF_PADDING = 15
LINUX_WINDOW = (PROGRAMS[payload.LINUX_PLATFORM][:ELF_PADDING] + b"\x01"
                + PROGRAMS[payload.LINUX_PLATFORM][ELF_PADDING + 1:])
WINDOW_PROGRAMS = {payload.WINDOWS_PLATFORM: PROGRAMS[payload.WINDOWS_PLATFORM],
                   payload.LINUX_PLATFORM: LINUX_WINDOW}
WINDOW_BUNDLE = b"PK window bundle"
BETA = "1.0.0-beta"
FONT_NOTICES = ("OFL-AlmendraSC-Regular.txt", "OFL-MedievalSharp.txt", "NOTICE-AuntJudy.txt")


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
        args = SimpleNamespace(output=self.root / "publication", allow_dirty=False,
                               debug_output=self.root / "debug")
        with mock.patch("release.ROOT", self.root), mock.patch("release.platform.machine", return_value="AMD64"), mock.patch(
                "release.sys.platform", "win32"), mock.patch("release.devenv.WINDOWS", True), mock.patch(
                "release.version", return_value=self.tag[1:]), mock.patch(
                "release.subprocess.check_output", side_effect=["commit\n", ""]), mock.patch(
                "release.require_clean_launcher_source"), mock.patch(
                "release.devenv.environment", return_value={}), mock.patch(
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
            args = SimpleNamespace(output=self.root / "publication", allow_dirty=False,
                                   debug_output=self.root / "debug")
            with self.subTest(system=system), mock.patch("release.ROOT", self.root), mock.patch(
                    "release.platform.machine", return_value="x86_64"), mock.patch(
                    "release.sys.platform", system), mock.patch("release.devenv.WINDOWS", windows), mock.patch(
                    "release.version", return_value=self.tag[1:]), mock.patch(
                    "release.subprocess.check_output", side_effect=["commit\n", ""]), mock.patch(
                    "release.require_clean_launcher_source"), mock.patch(
                    "release.window_bundle.require_build_system"), mock.patch(
                    "release.devenv.environment", return_value={}), mock.patch(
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
                        {"GDL_BUILD_TESTS": "OFF"}, {"GDL_HARDEN_ALL": "ON"},
                        {"GDL_SANITIZE": "ON"}):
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
        self.assertEqual((defaults["GDL_HARDEN_ALL"], defaults["GDL_SANITIZE"]), ("OFF", "OFF"))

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

    def test_networking_notices_require_locked_target_graph_and_nonempty_output(self):
        for windows, target in ((True, "x86_64-pc-windows-msvc"),
                                (False, "x86_64-unknown-linux-gnu")):
            with self.subTest(windows=windows), mock.patch("release.devenv.WINDOWS", windows), mock.patch(
                    "release.devenv.environment", return_value={}), mock.patch(
                    "release.subprocess.run") as run:
                def generate(command, **kwargs):
                    self.assertIn("--locked", command)
                    self.assertIn("--fail", command)
                    self.assertNotIn("--config", command)
                    self.assertEqual(command[command.index("--target") + 1], target)
                    self.assertEqual(command[command.index("--manifest-path") + 1],
                                     str(release.ROOT / "src/engine/net/iroh/Cargo.toml"))
                    template = Path(command[command.index("--output-file") - 1])
                    self.assertEqual(template, ROOT / "scripts/release/rust-licenses.hbs")
                    self.assertTrue(template.is_file())
                    self.assertEqual(kwargs["env"]["CARGO_HOME"], str(release.ROOT / "build/cargo-home"))
                    self.assertTrue(kwargs["env"]["RUSTUP_TOOLCHAIN"])
                    Path(command[command.index("--output-file") + 1]).write_text("Notice\n" * 200)
                run.side_effect = generate
                self.assertEqual(networking_notices(self.root), [(self.root / "rust.txt", "licenses/rust.txt")])
                (self.root / "rust.txt").unlink()
                run.side_effect = None
                with self.assertRaisesRegex(ValueError, "Missing Rust crate notices"):
                    networking_notices(self.root)

    def test_launcher_notices_name_its_crates_its_fonts_and_on_windows_webview2(self):
        for windows, target in ((True, "x86_64-pc-windows-msvc"),
                                (False, "x86_64-unknown-linux-gnu")):
            staging = self.root / f"staging-{target}"
            staging.mkdir()
            commands = []

            def generate(command, **kwargs):
                commands.append((command, kwargs))
                Path(command[command.index("--output-file") + 1]).write_text("Notice\n" * 200)
            with self.subTest(windows=windows), mock.patch("release.devenv.WINDOWS", windows), mock.patch(
                    "release.devenv.environment", return_value={}), mock.patch(
                    "release.subprocess.run", side_effect=generate):
                files = release.launcher_program_notices(staging)
                ((command, options),) = commands
                for flag in ("--locked", "--fail"):
                    self.assertIn(flag, command)
                self.assertEqual(command[command.index("--target") + 1], target)
                self.assertEqual(Path(command[command.index("--manifest-path") + 1]),
                                 ROOT / "src/launcher/desktop/Cargo.toml")
                self.assertEqual(Path(command[command.index("--config") + 1]), ROOT / "src/launcher/about.toml")
                self.assertTrue((ROOT / "src/launcher/about.toml").is_file())
                self.assertEqual(Path(command[command.index("--output-file") - 1]),
                                 ROOT / "scripts/release/rust-licenses.hbs")
                self.assertEqual(options["env"]["CARGO_HOME"], str(ROOT / "build/cargo-home"))
                expected = [(staging / "launcher-rust.txt", "licenses/launcher/rust.txt")]
                expected += [(ROOT / "src/launcher/ui/fonts" / name, f"licenses/launcher/fonts/{name}")
                             for name in FONT_NOTICES]
                if windows:
                    expected.append((ROOT / "src/launcher/desktop/licenses/webview2.txt",
                                     "licenses/launcher/webview2.txt"))
                self.assertEqual(files, expected)
                with mock.patch("release.subprocess.run",
                                side_effect=lambda command, **_: Path(
                                    command[command.index("--output-file") + 1]).write_text("short")):
                    with self.assertRaisesRegex(ValueError, "Missing Rust crate notices"):
                        release.launcher_program_notices(staging)

    def test_the_webview2_loader_licence_is_checked_in(self):
        notice = ROOT / "src/launcher/desktop/licenses/webview2.txt"
        self.assertTrue(notice.is_file())
        self.assertTrue(notice.read_text(encoding="utf-8").startswith(
            "Copyright (C) Microsoft Corporation. All rights reserved."))

    def test_third_party_notice_names_the_launcher_and_no_frozen_installer(self):
        staging = self.root / "staging"
        staging.mkdir()
        with mock.patch("release.dependency_notices", return_value=[]), mock.patch(
                "release.networking_notices", return_value=[]), mock.patch(
                "release.launcher_program_notices", return_value=[]):
            files = release.licenses(self.root / "build", staging)
        self.assertEqual([name for _, name in files], ["licenses/project.txt", "licenses/THIRD-PARTY.txt"])
        text = files[-1][0].read_text(encoding="utf-8")
        for word in ("Qt", "PySide", "PyInstaller", "Python", "installer"):
            self.assertNotIn(word, text)
        self.assertIn("licenses/launcher/rust.txt", text)
        self.assertIn("licenses/launcher/webview2.txt", text)
        self.assertIn("licenses/launcher/linux/packages.txt", text)
        self.assertIn("LD_PRELOAD", text)

    def test_a_notice_larger_than_the_licence_page_shows_is_refused(self):
        notice = self.root / "notice.txt"
        notice.write_bytes(b"n" * release.MAX_NOTICE_LEN)
        release.require_readable_notices([(notice, "licenses/vcpkg/zlib.txt")])
        with notice.open("ab") as stream:
            stream.write(b"n")
        release.require_readable_notices([(notice, "gauntlet.exe")])
        with self.assertRaisesRegex(ValueError, "licence page"):
            release.require_readable_notices([(notice, "licenses/vcpkg/zlib.txt")])

    def test_the_launcher_source_must_hold_only_its_generated_folder_besides_git_files(self):
        for listed, clean in (("", True), ("!! src/launcher/desktop/gen/\n", True),
                              ("?? src/launcher/desktop/stray.rs\n", False),
                              ("!! src/launcher/target/\n", False),
                              ("!! src/launcher/desktop/gen/\n M src/launcher/ui/index.html\n", False),
                              ("!! src/launcher/desktop/gen/schemas/\n", False)):
            with self.subTest(listed=listed), mock.patch(
                    "release.subprocess.check_output", return_value=listed) as check_output:
                if clean:
                    release.require_clean_launcher_source()
                else:
                    with self.assertRaisesRegex(ValueError, "launcher's source"):
                        release.require_clean_launcher_source()
            self.assertEqual(check_output.call_args.args[0],
                             ["git", "status", "--porcelain", "--ignored=traditional",
                              "--untracked-files=normal", "--", "src/launcher"])

    def test_the_launcher_must_link_its_c_runtime_and_webview2_loader_statically(self):
        allowed = ("kernel32.dll", "api-ms-win-crt-runtime-l1-1-0.dll", "api-ms-win-crt-heap-l1-1-0.dll")
        with mock.patch("release.package.pe_imports", return_value=allowed):
            release.require_launcher_imports(self.root / "launcher.exe")
        for refused in ("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcr120.dll",
                        "concrt140.dll", "vccorlib140.dll", "ucrtbased.dll", "webview2loader.dll"):
            with self.subTest(refused=refused), mock.patch(
                    "release.package.pe_imports", return_value=(*allowed, refused)):
                with self.assertRaisesRegex(ValueError, refused):
                    release.require_launcher_imports(self.root / "launcher.exe")

    def test_the_launcher_programs_come_from_the_release_profile_and_a_failed_build_stops_the_release(self):
        import launcher
        suffix = ".exe" if sys.platform == "win32" else ""
        with mock.patch.object(launcher, "build_release_programs", return_value=0) as build:
            window, headless = release.build_launcher_programs()
        build.assert_called_once_with()
        self.assertEqual((window, headless), (launcher.RELEASE_PROGRAMS / launcher.WINDOW_PROGRAM,
                                              launcher.RELEASE_PROGRAMS / launcher.HEADLESS_PROGRAM))
        self.assertEqual((window.name, headless.name),
                         ("gdl-launcher" + suffix, "gdl-launcher-headless" + suffix))
        self.assertEqual(window.parent, ROOT / "build/launcher/release")
        with mock.patch.object(launcher, "build_release_programs", return_value=101):
            with self.assertRaisesRegex(RuntimeError, "exit code 101"):
                release.build_launcher_programs()

    def test_the_window_check_runs_under_xvfb_only_on_linux_without_a_display(self):
        program = self.root / "launcher"
        report = self.root / "check-window.log"
        for windows, environment, wrapped in ((True, {}, False), (False, {}, True),
                                              (False, {"DISPLAY": ":0"}, False),
                                              (False, {"WAYLAND_DISPLAY": "wayland-0"}, False)):
            with self.subTest(windows=windows, environment=environment), mock.patch(
                    "release.devenv.WINDOWS", windows), mock.patch.dict(
                    os.environ, environment, clear=True), mock.patch("release.subprocess.run") as run:
                release.check_release_window(program, self.root)
            command = run.call_args.args[0]
            self.assertEqual(command[:2] == ["xvfb-run", "-a"], wrapped)
            self.assertEqual(command[-4:], [str(program), "--check-window", "--diagnostic-log", str(report)])
            self.assertEqual(run.call_args.kwargs["timeout"], release.WINDOW_CHECK_TIMEOUT)
        report.write_text("the page never reported", encoding="utf-8")
        with mock.patch("release.devenv.WINDOWS", True), mock.patch(
                "release.subprocess.run", side_effect=subprocess.CalledProcessError(3, "launcher")):
            with self.assertRaisesRegex(RuntimeError, "the page never reported"):
                release.check_release_window(program, self.root)

    def test_the_window_check_keeps_its_xdg_folders_under_the_staging_folder(self):
        xdg = self.root / "xdg"
        caller = {"PATH": "kept", "DISPLAY": ":0", "XDG_STATE_HOME": "/home/builder/.local/state",
                  "XDG_CONFIG_HOME": "/home/builder/.config"}
        for windows in (False, True):
            with self.subTest(windows=windows), mock.patch("release.devenv.WINDOWS", windows), \
                    mock.patch.dict(os.environ, caller, clear=True), \
                    mock.patch("release.subprocess.run") as run:
                release.check_release_window(self.root / "launcher", self.root)
                self.assertEqual(dict(os.environ), caller)
            environment = run.call_args.kwargs["env"]
            self.assertEqual({name: environment[name] for name in release.XDG_FOLDERS},
                             {"XDG_CACHE_HOME": str(xdg / "cache"),
                              "XDG_STATE_HOME": str(xdg / "state"),
                              "XDG_DATA_HOME": str(xdg / "data"),
                              "XDG_CONFIG_HOME": str(xdg / "config")})
            self.assertEqual((environment["PATH"], environment["DISPLAY"]), ("kept", ":0"))
            self.assertEqual(sorted(path.name for path in xdg.iterdir()),
                             ["cache", "config", "data", "state"])

    def test_a_failed_window_check_reports_the_entry_log_when_there_is_one(self):
        log = (self.root / "xdg" / "state" / "io.github.sabishii-bit.gdl-launcher" / "logs"
               / "entry.log")

        def failing(written):
            def run(command, **options):
                if written:
                    entry_log = (Path(options["env"]["XDG_STATE_HOME"])
                                 / "io.github.sabishii-bit.gdl-launcher" / "logs" / "entry.log")
                    entry_log.parent.mkdir(parents=True, exist_ok=True)
                    entry_log.write_text("entry: the window copy was refused\n", encoding="utf-8")
                raise subprocess.CalledProcessError(1, command)
            return run
        for written in (False, True):
            with self.subTest(written=written), mock.patch("release.devenv.WINDOWS", True), \
                    mock.patch("release.subprocess.run", side_effect=failing(written)), \
                    self.assertRaises(RuntimeError) as caught:
                release.check_release_window(self.root / "launcher", self.root)
            message = str(caught.exception)
            self.assertTrue(message.startswith("The launcher file failed its window self-check:\n"
                                               "no window report was written"))
            if written:
                self.assertTrue(message.endswith(f"\n{log}:\nentry: the window copy was refused\n"))
            else:
                self.assertNotIn("entry.log", message)

    def test_the_entry_logs_folder_is_named_by_the_windows_identifier(self):
        config = json.loads((ROOT / "src" / "launcher" / "desktop" / "tauri.conf.json")
                            .read_text(encoding="utf-8"))
        self.assertEqual(release.LAUNCHER_IDENTIFIER, config["identifier"])

    def test_check_launcher_tools_prints_how_many_notices_it_verified(self):
        notice = self.root / "notice.txt"
        notice.write_text("notice", encoding="utf-8")
        out = io.StringIO()
        with mock.patch("release.ROOT", self.root), mock.patch(
                "release.networking_notices", return_value=[(notice, "licenses/rust.txt")]), mock.patch(
                "release.launcher_program_notices", return_value=[(notice, "licenses/launcher/rust.txt")] * 4), \
                mock.patch.object(sys, "argv", ["release.py", "check-launcher-tools"]), \
                contextlib.redirect_stdout(out):
            release.main()
        self.assertEqual(out.getvalue(), "Verified 5 launcher dependency notices\n")
        self.assertEqual(list((self.root / "build").iterdir()), [])
        with mock.patch.object(sys, "argv", ["release.py", "check-installer-tools"]), \
                contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            release.main()

    def test_check_launcher_tools_refuses_a_notice_larger_than_the_licence_page_shows(self):
        notice = self.root / "notice.txt"
        notice.write_text("notice", encoding="utf-8")
        oversized = self.root / "oversized.txt"
        oversized.write_bytes(b"n" * (release.MAX_NOTICE_LEN + 1))
        out = io.StringIO()
        with mock.patch("release.ROOT", self.root), mock.patch(
                "release.networking_notices", return_value=[(notice, "licenses/rust.txt")]), mock.patch(
                "release.launcher_program_notices", return_value=[(oversized, "licenses/launcher/rust.txt")]), \
                mock.patch.object(sys, "argv", ["release.py", "check-launcher-tools"]), \
                contextlib.redirect_stdout(out):
            with self.assertRaisesRegex(ValueError, "licence page"):
                release.main()
        self.assertEqual(out.getvalue(), "")
        self.assertEqual(list((self.root / "build").iterdir()), [])

    def test_version_and_tag_are_semver_and_identical(self):
        path = self.root / "VERSION"
        path.write_text("0.1.0-alpha.1\n")
        self.assertEqual(version(self.root), "0.1.0-alpha.1")
        self.assertEqual(validate_tag("v0.1.0-alpha.1", self.root), "v0.1.0-alpha.1")
        with self.assertRaises(ValueError):
            validate_tag("v0.1.0-alpha.2", self.root)
        for text in ("0.1.0", "0.1.0-alpha.0", "1.0.0-beta.2", "1.0.0-rc.1", "1.0.0+build.123"):
            path.write_text(text)
            self.assertEqual(version(self.root), text)
            self.assertEqual(validate_tag("v" + text, self.root), "v" + text)
        for text in ("v0.1.0-alpha.1", "00.1.0-alpha.1", "0.1.0-alpha.01", "1.0.0+", "1.0"):
            path.write_text(text)
            with self.assertRaises(ValueError):
                version(self.root)


class ReleaseTestProgramTests(unittest.TestCase):
    def ctest_programs(self, folder):
        built = set(release.BUILD_TARGETS)
        commands, discovered = {}, set()
        for build_file in (*folder.rglob("CMakeLists.txt"), *folder.rglob("*.cmake")):
            text = re.sub(r"#[^\n]*", "", build_file.read_text(encoding="utf-8"))
            for target, names in re.findall(r"add_dependencies\(\s*([^\s)]+)([^)]*)\)", text):
                if target in release.BUILD_TARGETS:
                    built.update(names.split())
            for name, program in re.findall(r"add_test\(\s*NAME\s+([^\s)]+)\s+COMMAND\s+([^\s)]+)", text):
                commands[name] = program
            discovered.update(re.findall(r"catch_discover_tests\(\s*([^\s)]+)", text))
        return commands, discovered, {*commands.values(), *discovered} - built

    def test_every_ctest_program_is_built_by_the_release_targets(self):
        commands, discovered, unbuilt = self.ctest_programs(ROOT / "tests")
        self.assertIn("legends_song_timing", commands)
        self.assertIn("expansion_audio_smoke", commands)
        self.assertIn("tests", discovered)
        self.assertIn("addonreadertests", discovered)
        self.assertEqual(unbuilt, set())

    def test_a_program_that_only_a_list_file_registers_must_be_built_too(self):
        with tempfile.TemporaryDirectory(prefix="gdl release program tests ") as temporary:
            folder = Path(temporary)
            (folder / "lists").mkdir()
            (folder / "CMakeLists.txt").write_text(
                "add_dependencies(tests listed)\n# add_dependencies(tests found)\n"
                "add_dependencies(other found)\ncatch_discover_tests(reader)\n", encoding="utf-8")
            (folder / "lists" / "Programs.cmake").write_text(
                "add_dependencies(tests\n    reader)\ncatch_discover_tests(\n    found TEST_PREFIX \"found.\")\n"
                "add_test(NAME smoke COMMAND listed)\nadd_test(NAME song COMMAND added)\n", encoding="utf-8")
            self.assertEqual(self.ctest_programs(folder), (
                {"smoke": "listed", "song": "added"}, {"reader", "found"}, {"found", "added"}))


class ReleaseBuildTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl release build tests ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / "VERSION").write_text(BETA + "\n", encoding="utf-8")
        self.output = self.root / "out" / "releases"
        self.debug_output = self.root / "out" / "debug"
        self.calls = []
        self.windows_checked = []
        self.window_check_fails = False
        self.launcher_status = release.GENERATED_LAUNCHER_SOURCE + "\n"
        self.features = launcher_file.NO_FEATURES
        self.notice = b"GNU GENERAL PUBLIC LICENSE\n"
        self.sections = "  [ 1] .text PROGBITS 0000000000001000 001000 000010 00 AX 0 0 16\n"
        self.libraries = []
        self.game_libraries = []
        self.imports_refused = None
        self.member_report = None
        self.member_busy = 0
        self.payload_timeouts = []

    def system(self, windows):
        return payload.WINDOWS_PLATFORM if windows else payload.LINUX_PLATFORM

    def check_output(self, command, **_):
        self.calls.append(command)
        if command[:2] == ["git", "rev-parse"]:
            return "0123abcd\n"
        if command[:2] == ["git", "status"]:
            return self.launcher_status if "--ignored=traditional" in command else ""
        if command[:2] == ["git", "ls-files"]:
            return "data/config.json\n"
        if command[-1] == "--version":
            return BETA + "\n"
        if command[0] == "readelf":
            return self.sections
        raise AssertionError(f"unexpected command: {command}")

    def run_program(self, command, **options):
        self.calls.append(command)
        if command[0] == "objcopy":
            Path(command[-1]).write_bytes(b"debug information")
        elif command[0] == "strip":
            Path(command[command.index("-o") + 1]).write_bytes(b"stripped game")
        elif "--check-payload" in command:
            self.payload_timeouts.append((command[0], options.get("timeout")))
            self.assertTrue(os.access(command[0], os.X_OK))
            if os.name != "nt":
                self.assertEqual(stat.S_IMODE(os.stat(command[0]).st_mode), payload.LAUNCHER_MODE)
            member = Path(command[0]).name == payload.linux_member(BETA)
            if member and self.member_busy:
                self.member_busy -= 1
                raise OSError(errno.ETXTBSY, "Text file busy")
            if member and self.member_report is not None:
                return subprocess.CompletedProcess(command, *self.member_report)
            record = payload.runtime_build_info(Path(command[0]))
            return subprocess.CompletedProcess(
                command, 0, f"Verified {record['version']} ({record['platform']})\n{self.features}\n", "")
        elif "--check-window" in command:
            program = Path(command[command.index("--check-window") - 1])
            self.assertEqual({name: options["env"][name] for name in release.XDG_FOLDERS},
                             {name: str(program.parent / "xdg" / folder)
                              for name, folder in release.XDG_FOLDERS.items()})
            self.assertTrue(os.access(program, os.X_OK))
            if os.name != "nt":
                self.assertEqual(stat.S_IMODE(os.stat(program).st_mode), payload.LAUNCHER_MODE)
            if self.window_check_fails:
                raise subprocess.CalledProcessError(1, command)
            self.windows_checked.append(program.name)
        else:
            raise AssertionError(f"unexpected command: {command}")
        return subprocess.CompletedProcess(command, 0, "", "")

    def build(self, windows):
        system = self.system(windows)
        programs = self.root / "programs"
        programs.mkdir(exist_ok=True)
        window, headless = programs / "gdl-launcher", programs / "gdl-launcher-headless"
        self.programs = (window, headless)
        window.write_bytes(WINDOW_PROGRAMS[system])
        headless.write_bytes(PROGRAMS[system])
        self.game = self.root / "build" / f"release-{system}" / "bin" / ("gauntlet.exe" if windows else "gauntlet")
        self.game.parent.mkdir(parents=True, exist_ok=True)
        self.game.write_bytes(b"game with debug information")
        config = self.root / "data" / "config.json"
        config.parent.mkdir(exist_ok=True)
        config.write_text("{}", encoding="utf-8")
        notice = self.root / "project-notice.txt"
        notice.write_bytes(self.notice)
        self.bundle = self.root / payload.WINDOW_BUNDLE_SECTION
        self.bundle.write_bytes(WINDOW_BUNDLE)
        args = SimpleNamespace(output=self.output, allow_dirty=False, debug_output=self.debug_output)
        display = {name: value for name, value in os.environ.items()
                   if name not in ("DISPLAY", "WAYLAND_DISPLAY")}
        with contextlib.ExitStack() as stack:
            for target, value in (("release.ROOT", self.root), ("release.sys.platform", "win32" if windows else "linux"),
                                  ("release.devenv.WINDOWS", windows)):
                stack.enter_context(mock.patch(target, value))
            for target, value in (("release.platform.machine", "AMD64" if windows else "x86_64"),
                                  ("release.version", BETA),
                                  ("release.devenv.environment", {"PATH": ""}),
                                  ("release.build_launcher_programs", (window, headless)),
                                  ("release.public_game_files", [(self.game, self.game.name),
                                                                 (config, "data/config.json"),
                                                                 *self.game_libraries]),
                                  ("release.licenses", [(notice, "licenses/project.txt")]),
                                  ("release.window_bundle.require_build_system", None),
                                  ("release.window_bundle.build_window_bundle", (self.bundle, {})),
                                  ("release.bundle_audit.require_window_bundle", frozenset()),
                                  ("release.linux_notices.bundle_notices", []),
                                  ("release.compiler_runtime_files", self.libraries)):
                stack.enter_context(mock.patch(target, return_value=value))
            self.linux_imports = stack.enter_context(mock.patch.object(
                elf_imports, "require_linux_imports",
                side_effect=elf_imports.ImportsError(self.imports_refused)
                if self.imports_refused else None))
            self.devenv_run = stack.enter_context(mock.patch("release.devenv.run"))
            self.imports = stack.enter_context(mock.patch(
                "release.package.pe_imports", return_value=("kernel32.dll", "api-ms-win-crt-runtime-l1-1-0.dll")))
            self.check_sections = stack.enter_context(mock.patch.object(
                launcher_file, "check_sections", wraps=launcher_file.check_sections))
            self.assemble = stack.enter_context(mock.patch.object(
                launcher_file, "assemble", wraps=launcher_file.assemble))
            stack.enter_context(mock.patch("release.subprocess.check_output", side_effect=self.check_output))
            stack.enter_context(mock.patch("release.subprocess.run", side_effect=self.run_program))
            stack.enter_context(mock.patch.dict(os.environ, display, clear=True))
            stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            build_release(args)

    def outputs(self, windows):
        system = self.system(windows)
        return (self.output / payload.launcher_asset(BETA, system),
                self.output / payload.licences_asset(BETA, system),
                self.output / payload.checksums_asset(BETA, system))

    def assert_checksum_list(self, windows):
        launcher, licences, listed = self.outputs(windows)
        expected = "".join(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}\n"
                           for path in (launcher, licences))
        self.assertEqual(listed.read_bytes(), expected.encode("ascii"))
        with zipfile.ZipFile(licences) as archive:
            self.assertEqual(archive.namelist(), ["licenses/project.txt"])

    def runtime_record(self, launcher_file_path):
        found = payload.read_sections(launcher_file_path, verify=True)
        (section,) = [section for section in found.sections
                      if section.name == payload.RUNTIME_SECTION]
        data = launcher_file_path.read_bytes()[section.offset:section.offset + section.size]
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            return json.loads(archive.read("build-info.json")), archive.read(self.game.name)

    def assert_runtime_checked(self, windows):
        twin, *members = [command for command in self.calls if command[1:] == ["--check-payload"]]
        self.assertEqual(Path(twin[0]).name, "gdl-launcher-headless")
        (call,) = self.check_sections.call_args_list
        staged, *rest = call.args
        self.assertEqual(members, [] if windows else [[str(staged), "--check-payload"]])
        self.assertEqual(self.payload_timeouts,
                         [(twin[0], launcher_file.CHECK_TIMEOUT),
                          *((str(staged), launcher_file.CHECK_TIMEOUT) for _ in members)])
        self.assertEqual(staged.parent, Path(twin[0]).parent)
        self.assertEqual(staged.name, self.outputs(windows)[0].name if windows else payload.linux_member(BETA))
        self.assertEqual(rest, [BETA, self.system(windows), not windows])
        (assembled,) = self.assemble.call_args_list
        window = self.programs[0] if windows else self.bundle
        self.assertEqual(assembled.args, (self.system(windows), window, self.programs[1],
                                          staged.parent / payload.RUNTIME_SECTION, staged,
                                          not windows))

    def test_a_windows_build_writes_the_launcher_its_licences_and_their_checksum_list(self):
        self.build(windows=True)
        launcher, _, _ = self.outputs(True)
        self.assertEqual(sorted(path.name for path in self.output.iterdir()),
                         sorted(path.name for path in self.outputs(True)))
        for path in self.output.iterdir():
            self.assertFalse(path.name.endswith("-runtime.zip"))
            self.assertNotIn("-setup", path.name)
        self.assert_checksum_list(True)
        self.assertTrue(launcher.read_bytes().startswith(PROGRAMS[payload.WINDOWS_PLATFORM]))
        launcher_file.check_sections(launcher, BETA, payload.WINDOWS_PLATFORM)
        record, game = self.runtime_record(launcher)
        self.assertEqual((record["commit"], record["executable"]), ("0123abcd", "gauntlet.exe"))
        self.assertEqual(game, b"game with debug information")
        self.assertEqual(self.windows_checked, [launcher.name])
        self.assert_runtime_checked(True)
        self.imports.assert_called_once()
        self.linux_imports.assert_not_called()
        commands = [call.args[0] for call in self.devenv_run.call_args_list]
        self.assertEqual([command[:2] for command in commands], [["cmake", "--preset"], ["cmake", "--build"],
                                                                 ["ctest", "--test-dir"]])
        for call in self.devenv_run.call_args_list:
            self.assertTrue(call.kwargs["env"]["RUSTUP_TOOLCHAIN"])
        self.assertFalse(self.debug_output.exists())

    def test_a_linux_build_tars_the_launcher_and_keeps_the_debug_information_apart(self):
        for name in ("libstdc++.so.6", "libgcc_s.so.1"):
            library = self.root / "compiler" / name
            library.parent.mkdir(exist_ok=True)
            library.write_bytes(name.encode("ascii"))
            self.libraries.append((library, f"lib/{name}"))
        extra = self.root / "build" / "libextra.so.1"
        extra.parent.mkdir(exist_ok=True)
        extra.write_bytes(b"a library the game build left beside it")
        self.game_libraries.append((extra, extra.name))
        self.build(windows=False)
        launcher, _, listed = self.outputs(False)
        self.assertEqual(sorted(path.name for path in self.output.iterdir()),
                         sorted(path.name for path in self.outputs(False)))
        self.assertTrue(launcher.name.endswith("-linux-x64-launcher.tar.gz"))
        self.assert_checksum_list(False)
        self.assertIn(launcher.name, listed.read_text(encoding="ascii"))
        with tarfile.open(launcher, "r:gz") as archive:
            (member,) = archive.getmembers()
            self.assertEqual((member.name, member.mode, member.isreg()),
                             (payload.linux_member(BETA), payload.LAUNCHER_MODE, True))
            unpacked = self.root / "unpacked"
            unpacked.write_bytes(archive.extractfile(member).read())
        self.assertTrue(unpacked.read_bytes().startswith(payload.ELFMAG))
        launcher_file.check_sections(unpacked, BETA, payload.LINUX_PLATFORM, bundled=True)
        found = payload.read_sections(unpacked, verify=True)
        window, headless = self.programs
        self.assertEqual(unpacked.read_bytes()[:found.program_length], headless.read_bytes())
        self.assertEqual([(section.name, section.sha256) for section in found.sections][:1],
                         [(payload.WINDOW_BUNDLE_SECTION, hashlib.sha256(WINDOW_BUNDLE).hexdigest())])
        member_check = self.calls.index([str(self.staged_member()), "--check-payload"])
        window_check = next(index for index, command in enumerate(self.calls)
                            if "--check-window" in command)
        self.assertLess(member_check, window_check)
        self.assertEqual(self.calls[window_check][2], str(self.staged_member()))
        record, game = self.runtime_record(unpacked)
        self.assertEqual(game, b"stripped game")
        self.assertEqual(record["files"]["gauntlet"], hashlib.sha256(b"stripped game").hexdigest())
        debug = self.debug_output / f"gauntlet-{BETA}-linux-x64.debug"
        self.assertEqual(debug.read_bytes(), b"debug information")
        self.assertEqual(self.windows_checked, [payload.linux_member(BETA)])
        self.assert_runtime_checked(False)
        self.imports.assert_not_called()
        names = [command[0] for command in self.calls]
        objcopy, strip = names.index("objcopy"), names.index("strip")
        stripped = Path(self.calls[strip][self.calls[strip].index("-o") + 1])
        checked = self.calls.index([str(stripped), "--version"])
        self.assertLess(objcopy, strip)
        self.assertLess(strip, checked)
        self.assertEqual(stripped.name, "gauntlet")
        window, headless = self.programs
        self.linux_imports.assert_called_once_with(
            headless, window, [stripped, extra, *(library for library, _ in self.libraries)])
        self.assertEqual(self.calls[objcopy][-2], str(self.game))
        staged_debug = Path(self.calls[objcopy][-1])
        self.assertEqual(staged_debug.name, debug.name)
        self.assertNotIn(self.debug_output, staged_debug.parents)
        window_check = next(command for command in self.calls if "--check-window" in command)
        self.assertEqual(window_check[:2], ["xvfb-run", "-a"])

    def staged_member(self):
        (call,) = self.assemble.call_args_list
        return call.args[4]

    def test_a_linux_member_started_while_its_file_is_busy_is_started_again(self):
        self.member_busy = 1
        with mock.patch.object(launcher.time, "sleep") as slept:
            self.build(windows=False)
        member = [str(self.staged_member()), "--check-payload"]
        starts = [index for index, command in enumerate(self.calls) if command == member]
        self.assertEqual(len(starts), 2)
        slept.assert_called()
        window_check = next(index for index, command in enumerate(self.calls)
                            if "--check-window" in command)
        self.assertLess(starts[-1], window_check)
        self.assertEqual(self.windows_checked, [payload.linux_member(BETA)])
        self.assertTrue(self.outputs(False)[0].is_file())

    def test_a_linux_member_whose_own_check_fails_is_refused_before_its_window_check(self):
        verified = f"Verified {BETA} ({payload.LINUX_PLATFORM})\n"
        for label, report in (
                ("a refusal", (3, "", "error: E_PAYLOAD (incomplete): no build-info.json")),
                ("another version", (0, f"Verified 0.9.0 ({payload.LINUX_PLATFORM})\n"
                                        "Features: none\n", "")),
                ("a feature", (0, f"{verified}Features: test-hooks\n", "")),
                ("a line more", (0, f"{verified}Features: none\nmore\n", ""))):
            with self.subTest(label):
                self.member_report = report
                self.calls = []
                with self.assertRaisesRegex(ValueError, "The launcher file's own check"):
                    self.build(windows=False)
                self.assert_nothing_written()
                self.assertFalse(any("--check-window" in command for command in self.calls))
        self.member_report = None
        self.build(windows=False)
        self.assert_checksum_list(False)

    def test_a_launcher_file_that_carries_another_window_than_the_one_built_is_refused(self):
        def digest(path):
            if path.name in ("gdl-launcher", payload.WINDOW_BUNDLE_SECTION):
                return "0" * 64
            return hashlib.sha256(path.read_bytes()).hexdigest()
        with mock.patch("release.digest", side_effect=digest):
            with self.assertRaisesRegex(ValueError, "another window bundle"):
                self.build(windows=False)
            self.assert_nothing_written()
            self.linux_imports.assert_not_called()
            self.build(windows=True)
        self.assert_checksum_list(True)

    def test_an_existing_output_is_refused_before_anything_is_built(self):
        for windows in (True, False):
            for index in range(3 if windows else 4):
                with self.subTest(windows=windows, index=index):
                    existing = [*self.outputs(windows),
                                self.debug_output / f"gauntlet-{BETA}-linux-x64.debug"][index]
                    existing.parent.mkdir(parents=True, exist_ok=True)
                    existing.write_bytes(b"earlier")
                    with self.assertRaisesRegex(ValueError, "already exists"):
                        self.build(windows)
                    self.devenv_run.assert_not_called()
                    existing.unlink()

    def test_a_failed_linux_build_leaves_no_output_and_no_debug_information_behind(self):
        self.window_check_fails = True
        with self.assertRaisesRegex(RuntimeError, "window self-check"):
            self.build(windows=False)
        self.assertEqual(list(self.output.iterdir()), [])
        self.assertFalse(self.debug_output.exists() and any(self.debug_output.iterdir()))
        self.window_check_fails = False
        self.build(windows=False)
        self.assert_checksum_list(False)
        self.assertEqual((self.debug_output / f"gauntlet-{BETA}-linux-x64.debug").read_bytes(),
                         b"debug information")

    def assert_nothing_written(self):
        self.assertEqual(list(self.output.iterdir()), [])
        self.assertFalse(self.debug_output.exists())
        self.assertEqual(self.windows_checked, [])

    def test_a_launcher_source_with_other_files_is_refused_before_anything_is_built(self):
        self.launcher_status = "?? src/launcher/desktop/stray.rs\n"
        for windows in (True, False):
            with self.subTest(windows=windows):
                with self.assertRaisesRegex(ValueError, "launcher's source"):
                    self.build(windows)
                self.devenv_run.assert_not_called()
                self.assertFalse(self.output.exists())

    def test_a_headless_program_that_reports_an_optional_feature_is_refused(self):
        self.features = "Features: test-hooks"
        for windows in (True, False):
            with self.subTest(windows=windows):
                with self.assertRaisesRegex(ValueError, "not 'Features: none'"):
                    self.build(windows)
                self.assert_nothing_written()
                self.check_sections.assert_not_called()

    def test_a_notice_larger_than_the_licence_page_shows_is_refused_before_the_runtime_is_packed(self):
        self.notice = b"n" * (release.MAX_NOTICE_LEN + 1)
        for windows in (True, False):
            with self.subTest(windows=windows):
                with self.assertRaisesRegex(ValueError, "licence page"):
                    self.build(windows)
                self.assert_nothing_written()
                self.assertNotIn(["--check-payload"], [command[1:] for command in self.calls])

    def test_a_launcher_file_that_carries_another_runtime_than_the_one_checked_is_refused(self):
        def digest(path):
            if path.name == payload.RUNTIME_SECTION:
                return "0" * 64
            return hashlib.sha256(path.read_bytes()).hexdigest()
        for windows in (True, False):
            with self.subTest(windows=windows), mock.patch("release.digest", side_effect=digest):
                with self.assertRaisesRegex(ValueError, "another runtime"):
                    self.build(windows)
                self.assert_nothing_written()
                self.imports.assert_not_called()

    def test_a_linux_program_beyond_its_measured_libraries_is_refused_before_its_window_check(self):
        self.imports_refused = "gauntlet needs GLIBC_2.40, above GLIBC_2.39"
        with self.assertRaisesRegex(ValueError, "GLIBC_2.40"):
            self.build(windows=False)
        self.assert_nothing_written()
        self.linux_imports.assert_called_once()
        self.assertFalse(any("--check-window" in command for command in self.calls))
        self.build(windows=True)
        self.linux_imports.assert_not_called()

    def test_a_stripped_game_that_still_carries_debug_sections_is_refused(self):
        self.sections = "  [27] .debug_info PROGBITS 0000000000000000 004000 000100 00 0 0 1\n"
        with self.assertRaisesRegex(ValueError, "debug sections"):
            self.build(windows=False)
        self.assert_nothing_written()
        self.assertNotIn(["--check-payload"], [command[1:] for command in self.calls])

    def test_debug_information_never_lands_in_the_published_folder(self):
        for debug_output in (self.output, self.output / "debug"):
            with self.subTest(debug_output=debug_output):
                self.debug_output = debug_output
                with self.assertRaisesRegex(ValueError, "outside --output"):
                    self.build(windows=False)
                self.devenv_run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
