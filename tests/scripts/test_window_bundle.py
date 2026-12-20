from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import Dict, List, Optional, Sequence
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
sys.path.insert(0, str(ROOT / "tests" / "scripts"))
import window_bundle
from elf_fixtures import elf_image

LIBC = "libc.so.6"
WEBKIT = window_bundle.WEBKIT_LIBRARY
WEBKIT_STRINGS = (b"/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1\0"
                  b"/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1/injected-bundle/\0"
                  b"/usr/lib/x86_64-linux-gnu\0")
GLOBAL_POLICY = """Package files:
 100 /var/lib/dpkg/status
     release a=now
 500 http://archive.ubuntu.com/ubuntu noble-updates/main amd64 Packages
     release v=24.04,o=Ubuntu,a=noble-updates,n=noble,l=Ubuntu,c=main,b=amd64
     origin archive.ubuntu.com
 500 https://ppa.example.org/ubuntu noble/main amd64 Packages
     release o=LP-PPA-example,a=noble,n=noble,l=Example,c=main,b=amd64
Pinned packages:
"""


def package_policy(version: str, source: str) -> str:
    return (f"pkg:\n  Installed: {version}\n  Candidate: {version}\n  Version table:\n"
            f" *** {version} 500\n        500 {source}\n        100 /var/lib/dpkg/status\n"
            "     0.9-1 500\n"
            "        500 http://archive.ubuntu.com/ubuntu noble-updates/main amd64 Packages\n")


UBUNTU_SOURCE = "http://archive.ubuntu.com/ubuntu noble-updates/main amd64 Packages"
PPA_SOURCE = "https://ppa.example.org/ubuntu noble/main amd64 Packages"


class FakeSystem:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.libraries = root / "usr" / "lib" / "x86_64-linux-gnu"
        self.outside = root / "opt" / "lib"
        self.helpers = self.libraries / "webkit2gtk-4.1"
        self.loaders = self.libraries / "gdk-pixbuf-2.0" / "2.10.0" / "loaders"
        self.modules = self.libraries / "gtk-3.0" / "3.0.0" / "immodules"
        self.schemas = root / "usr" / "share" / "glib-2.0" / "schemas"
        for folder in (self.libraries, self.outside, self.helpers / "injected-bundle",
                       self.loaders, self.modules, self.schemas):
            folder.mkdir(parents=True, exist_ok=True)
        self.layout = window_bundle.SystemLayout(
            webkit_helpers=self.helpers, im_modules=self.modules,
            im_query=root / "gtk-query-immodules-3.0",
            pixbuf_query=root / "gdk-pixbuf-query-loaders", schemas=self.schemas,
            library_folders=(self.libraries,))
        self.owners: Dict[str, str] = {}
        self.origins: Dict[str, str] = {}
        self.patched: List[Sequence[str]] = []
        self.library(WEBKIT, ["libfoo.so.1", "libX11.so.6", LIBC], payload=WEBKIT_STRINGS)
        self.library("libfoo.so.1", [LIBC])
        self.library("libgtk-3.so.0", ["libfoo.so.1", LIBC])
        for name in ("WebKitWebProcess", "WebKitNetworkProcess", "WebKitGPUProcess",
                     "MiniBrowser", "injected-bundle/libwebkit2gtkinjectedbundle.so"):
            self.write(self.helpers / name, elf_image([WEBKIT, LIBC]))
        self.write(self.loaders / "libpixbufloader-svg.so", elf_image(["libgtk-3.so.0"]))
        self.write(self.loaders / "libpixbufloader-tiff.so", elf_image(["libtiff.so.6"]))
        self.write(self.modules / "im-xim.so", elf_image(["libgtk-3.so.0"]))
        self.write(self.modules / "im-ibus.so", elf_image(["libibus-1.0.so.5"]))
        self.write(self.schemas / "org.gtk.Settings.FileChooser.gschema.xml",
                   b"<schema id='org.gtk.Settings.FileChooser'/>")
        self.program = root / "build" / "gdl-launcher"
        self.write(self.program, elf_image(["libgtk-3.so.0", WEBKIT, LIBC]))

    def write(self, path: Path, data: bytes, owner: str = "libwebkit2gtk-4.1-0") -> Path:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        self.owners[path.as_posix()] = owner
        return path

    def library(self, soname: str, needed: List[str], payload: bytes = b"",
                folder: Optional[Path] = None, runpath: Optional[str] = None) -> Path:
        package = soname.split(".so")[0].replace("_", "-") + "-0"
        self.origins.setdefault(package, UBUNTU_SOURCE)
        return self.write((folder or self.libraries) / soname,
                          elf_image(needed, runpath=runpath, payload=payload), package)

    def cache(self, copies: Sequence[str]) -> str:
        return "# generated\n" + "".join(f'"{copy}"\n"entry" "for" "{Path(copy).name}"\n\n'
                                         for copy in copies)

    def __call__(self, command: Sequence[str]) -> str:
        command = list(command)
        if command[:2] == ["pkg-config", "--variable=gdk_pixbuf_moduledir"]:
            return f"{self.loaders}\n"
        if command[0] in (str(self.layout.pixbuf_query), str(self.layout.im_query)):
            return self.cache(command[1:])
        if command[0] == "glib-compile-schemas":
            folder = Path(command[2])
            (folder / "gschemas.compiled").write_bytes(
                b"".join(path.read_bytes() for path in sorted(folder.glob("*.xml"))))
            return ""
        if command == ["ldconfig", "-p"]:
            return "".join(f"\t{path.name} (libc6,x86-64) => {path}\n"
                           for path in sorted(self.libraries.glob("*.so*"))) + (
                "\tlibfoo.so.1 (libc6) => /usr/lib32/libfoo.so.1\n")
        if command[0] == "patchelf":
            self.patched.append(command)
            return ""
        if command[:2] == ["dpkg-query", "-S"]:
            if command[2] not in self.owners:
                raise subprocess.CalledProcessError(1, command)
            return f"{self.owners[command[2]]}:amd64: {command[2]}\n"
        if command[:2] == ["dpkg-query", "-W"]:
            return f"1.0-1\t{command[-1]}-source\t1.0-1\n"
        if command == ["apt-cache", "policy"]:
            return GLOBAL_POLICY
        if command[:2] == ["apt-cache", "policy"]:
            return package_policy("1.0-1", self.origins.get(command[2], UBUNTU_SOURCE))
        raise AssertionError(f"unexpected command {command}")


class WindowBundleTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.system = FakeSystem(self.root / "system")

    def build(self, staging: str = "staging"):
        return window_bundle.build_window_bundle(self.system.program, self.root / staging,
                                                 self.system, self.system.layout)

    def refused(self, pattern: str) -> None:
        self.attempts = getattr(self, "attempts", 0) + 1
        with self.assertRaisesRegex(window_bundle.BundleError, pattern):
            self.build(f"attempt {self.attempts}")

    def test_the_bundle_holds_the_closure_without_host_libraries(self):
        bundle, sources = self.build()
        with zipfile.ZipFile(bundle) as archive:
            names = set(archive.namelist())
            manifest = json.loads(archive.read(window_bundle.MANIFEST))
            webkit = archive.read(f"usr/lib/{WEBKIT}")
            loaders = archive.read(window_bundle.PIXBUF_CACHE).decode()
            modules = archive.read(window_bundle.IM_CACHE).decode()
            infos = archive.infolist()
        helpers = window_bundle.HELPERS
        self.assertEqual(names, {
            window_bundle.MANIFEST, window_bundle.PROGRAM, f"usr/lib/{WEBKIT}",
            "usr/lib/libfoo.so.1", "usr/lib/libgtk-3.so.0", "usr/lib/libpixbufloader-svg.so",
            "usr/lib/im-xim.so", f"{helpers}/WebKitWebProcess", f"{helpers}/WebKitNetworkProcess",
            f"{helpers}/WebKitGPUProcess", f"{helpers}/{window_bundle.INJECTED_BUNDLE}",
            window_bundle.PIXBUF_CACHE, window_bundle.IM_CACHE, window_bundle.COMPILED_SCHEMAS})
        self.assertEqual(sorted(entry["path"] for entry in manifest["files"] if entry["program"]),
                         sorted([window_bundle.PROGRAM, f"{helpers}/WebKitWebProcess",
                                 f"{helpers}/WebKitNetworkProcess",
                                 f"{helpers}/WebKitGPUProcess"]))
        self.assertEqual(manifest["environment"],
                         [{"name": name, "path": path} for name, path in window_bundle.ENVIRONMENT])
        self.assertEqual(webkit.count(window_bundle.WEBKIT_RELATIVE_PREFIX), 3)
        self.assertNotIn(window_bundle.WEBKIT_PREFIX, webkit)
        self.assertIn('"libpixbufloader-svg.so"\n', loaders)
        self.assertIn('"im-xim.so"\n', modules)
        self.assertNotIn("#", loaders)
        self.assertTrue(all(info.date_time == window_bundle.ZIP_TIME for info in infos))
        self.assertNotIn(window_bundle.PROGRAM, [path for path in sources
                                                 if sources[path] != self.system.program])
        self.assertEqual(sources["usr/lib/libfoo.so.1"], self.system.libraries / "libfoo.so.1")

    def test_every_elf_gets_the_runpath_of_its_folder(self):
        self.build()
        runpaths = {Path(command[3]).relative_to(self.root / "staging" / "window").as_posix():
                    command[2] for command in self.system.patched}
        helpers = window_bundle.HELPERS
        self.assertEqual(runpaths[window_bundle.PROGRAM], "$ORIGIN/../lib")
        self.assertEqual(runpaths["usr/lib/libfoo.so.1"], "$ORIGIN")
        self.assertEqual(runpaths["usr/lib/im-xim.so"], "$ORIGIN")
        self.assertEqual(runpaths[f"{helpers}/WebKitWebProcess"], "$ORIGIN/../..")
        self.assertEqual(runpaths[f"{helpers}/{window_bundle.INJECTED_BUNDLE}"],
                         "$ORIGIN/../../..")

    def test_two_builds_write_the_same_bytes(self):
        first, _ = self.build("one")
        second, _ = self.build("two")
        self.assertEqual(first.read_bytes(), second.read_bytes())

    def test_a_library_outside_the_multiarch_folders_is_refused(self):
        self.system.library("libbar.so.2", [LIBC], folder=self.system.outside)
        self.system.library("libfoo.so.1", ["libbar.so.2"], runpath="$ORIGIN/../../../opt/lib")
        self.refused("libbar.so.2.*outside the system's library folders")

    def test_a_library_no_folder_holds_is_refused(self):
        self.system.library("libfoo.so.1", ["libgone.so.3"])
        self.refused("libgone.so.3.*in no library folder")

    def test_an_unowned_file_and_a_foreign_package_are_refused(self):
        del self.system.owners[(self.system.libraries / "libfoo.so.1").as_posix()]
        self.refused("libfoo.so.1.*belongs to no installed package")
        self.system.owners[(self.system.libraries / "libfoo.so.1").as_posix()] = "libfoo-0"
        self.system.origins["libfoo-0"] = PPA_SOURCE
        self.refused("libfoo-0.*comes from LP-PPA-example, not Ubuntu")

    def test_a_missing_helper_and_a_changed_webkit_are_refused(self):
        self.system.write(self.system.libraries / WEBKIT,
                          elf_image([LIBC], payload=WEBKIT_STRINGS[:41]))
        self.refused("names /usr/lib/x86_64-linux-gnu 1 times, not 3")
        (self.system.helpers / "WebKitNetworkProcess").unlink()
        self.refused("lack WebKitNetworkProcess")

    def test_only_ubuntu_24_04_builds_the_bundle(self):
        release = self.root / "os-release"
        release.write_text('NAME="Ubuntu"\nID=ubuntu\nVERSION_ID="24.04"\n', encoding="utf-8")
        window_bundle.require_build_system(release)
        for text in ('ID=ubuntu\nVERSION_ID="22.04"\n', "ID=arch\n", "ID=debian\nVERSION_ID=12\n"):
            release.write_text(text, encoding="utf-8")
            with self.assertRaisesRegex(window_bundle.BundleError, "built on Ubuntu 24.04"):
                window_bundle.require_build_system(release)
        with self.assertRaisesRegex(window_bundle.BundleError, "built on Ubuntu 24.04"):
            window_bundle.require_build_system(self.root / "absent")

    def test_owners_are_found_through_the_usr_merge_alias(self):
        merged = "/usr/lib/x86_64-linux-gnu/libz.so.1"
        packages = window_bundle.UbuntuPackages(
            lambda command: (f"zlib1g:amd64: {merged}\n" if command[-1] == merged
                             else (_ for _ in ()).throw(subprocess.CalledProcessError(1, command))))
        self.assertEqual(packages.owner(Path("/lib/x86_64-linux-gnu/libz.so.1")), "zlib1g")
        self.assertEqual(window_bundle.alias("/lib/x86_64-linux-gnu/a"),
                         "/usr/lib/x86_64-linux-gnu/a")
        self.assertIsNone(window_bundle.alias("/opt/a"))

    def test_the_origin_is_the_installed_versions_archive(self):
        for source, origin in ((UBUNTU_SOURCE, "Ubuntu"), (PPA_SOURCE, "LP-PPA-example"),
                               ("/var/lib/dpkg/status", "local")):
            packages = window_bundle.UbuntuPackages(
                lambda command, source=source: GLOBAL_POLICY if len(command) == 2 else (
                    package_policy("1.0-1", source) if command[0] == "apt-cache"
                    else "1.0-1\tpkg-source\t1.0-1\n"))
            self.assertEqual(packages.record("pkg"),
                             ("pkg", "1.0-1", "pkg-source", "1.0-1", origin))

    def test_host_libraries_follow_the_window_systems_and_drivers_families(self):
        for host in ("libc.so.6", "libX11.so.6", "libxcb-shm.so.0", "libwayland-client.so.0",
                     "libdrm_amdgpu.so.1", "libEGL.so.1", "libxkbcommon.so.0", "libz.so.1"):
            self.assertTrue(window_bundle.is_host_library(host), host)
        for bundled in ("libgtk-3.so.0", WEBKIT, "libffi.so.8", "libxml2.so.2",
                        "libharfbuzz-icu.so.0"):
            self.assertFalse(window_bundle.is_host_library(bundled), bundled)

    def test_bundle_paths_are_relative_normalised_and_within_the_limits(self):
        self.assertIsNone(window_bundle.path_refusal("usr/lib/libfoo.so.1"))
        for refused in ("", "/usr/lib", "usr/../lib", "usr/./lib", "usr//lib", "usr\\lib",
                        "/".join(["d"] * 13), "x" * 256):
            self.assertIsNotNone(window_bundle.path_refusal(refused), refused)


if __name__ == "__main__":
    unittest.main()
