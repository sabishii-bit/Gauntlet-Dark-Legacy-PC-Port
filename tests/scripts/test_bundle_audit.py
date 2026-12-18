from __future__ import annotations

import hashlib
import json
from pathlib import Path
import sys
import tempfile
from typing import Dict, Optional, Tuple
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
sys.path.insert(0, str(ROOT / "tests" / "scripts"))
import bundle_audit
import window_bundle
from elf_fixtures import elf_image

LIBC = "libc.so.6"
HOST = frozenset({LIBC, "libX11.so.6"})
GLIBC = [(LIBC, ["GLIBC_2.2.5", "GLIBC_2.34"])]
WEBKIT_DATA = (b"\0".join(path.encode() for path in sorted(bundle_audit.WEBKIT_ABSOLUTE_PATHS))
               + b"\0" + b"\0".join([window_bundle.WEBKIT_RELATIVE_PREFIX] * 3)
               + b"\0/usr/bin/../lib/gcc/x86_64-linux-gnu/13/../../../../include/c++/13/array\0")
HELPERS = window_bundle.HELPERS


def runpath(bundled: str) -> str:
    return window_bundle.runpath_for(bundled)


def elf(bundled: str, needed=(LIBC,), versions=GLIBC, payload=b"", rpath=None,
        runpath_value: Optional[str] = None) -> bytes:
    return elf_image(list(needed), versions, runpath=runpath_value or runpath(bundled),
                     rpath=rpath, payload=payload)


def good_files() -> Dict[str, Tuple[bytes, bool]]:
    webkit = f"usr/lib/{window_bundle.WEBKIT_LIBRARY}"
    return {
        window_bundle.PROGRAM: (elf(window_bundle.PROGRAM, (window_bundle.WEBKIT_LIBRARY, LIBC)),
                                True),
        webkit: (elf(webkit, (LIBC, "libX11.so.6"), payload=WEBKIT_DATA), False),
        f"{HELPERS}/WebKitWebProcess": (elf(f"{HELPERS}/WebKitWebProcess"), True),
        f"{HELPERS}/WebKitNetworkProcess": (elf(f"{HELPERS}/WebKitNetworkProcess"), True),
        f"{HELPERS}/{window_bundle.INJECTED_BUNDLE}": (
            elf(f"{HELPERS}/{window_bundle.INJECTED_BUNDLE}"), False),
        window_bundle.COMPILED_SCHEMAS: (b"GVariant org.gtk.Settings.FileChooser", False),
        window_bundle.PIXBUF_CACHE: (b'"libpixbufloader-svg.so"\n', False),
        window_bundle.IM_CACHE: (b'"im-xim.so"\n', False),
    }


def manifest_of(files: Dict[str, Tuple[bytes, bool]]) -> dict:
    return {
        "schema": window_bundle.MANIFEST_SCHEMA, "program": window_bundle.PROGRAM,
        "workingFolder": window_bundle.WORKING_FOLDER, "dataFolder": window_bundle.DATA_FOLDER,
        "environment": [{"name": name, "path": path} for name, path in window_bundle.ENVIRONMENT],
        "files": [{"path": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                   "program": program} for name, (data, program) in sorted(files.items())]}


class BundleAuditTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.made = 0

    def zipped(self, files: Dict[str, Tuple[bytes, bool]], manifest: Optional[dict] = None,
               extra: Optional[Dict[str, bytes]] = None, link: Optional[str] = None) -> Path:
        self.made += 1
        path = self.root / f"bundle-{self.made}.zip"
        with zipfile.ZipFile(path, "x") as archive:
            archive.writestr(window_bundle.MANIFEST, json.dumps(manifest or manifest_of(files)))
            for name, (data, _) in sorted(files.items()):
                archive.writestr(name, data)
            for name, data in (extra or {}).items():
                archive.writestr(name, data)
            if link is not None:
                info = zipfile.ZipInfo(link)
                info.external_attr = 0o120777 << 16
                archive.writestr(info, b"/etc/passwd")
        return path

    def refused(self, path: Path, pattern: str, host=HOST) -> None:
        with self.assertRaisesRegex(bundle_audit.BundleAuditError, pattern):
            bundle_audit.require_window_bundle(path, host)

    def test_a_good_bundle_passes_and_names_its_host_libraries(self):
        self.assertEqual(bundle_audit.require_window_bundle(self.zipped(good_files()), HOST),
                         HOST)

    def test_a_changed_host_set_is_named(self):
        self.refused(self.zipped(good_files()), r"added \[\], removed \['libGL.so.1'\]",
                     HOST | {"libGL.so.1"})

    def test_versions_above_the_oldest_images_runtime_are_refused(self):
        for need, pattern in ((("libstdc++.so.6", ["GLIBCXX_3.4.34"]), "GLIBCXX_3.4.34"),
                              ((LIBC, ["GLIBC_2.40"]), "GLIBC_2.40"),
                              (("libstdc++.so.6", ["CXXABI_1.3.16"]), "CXXABI_1.3.16"),
                              (("libgcc_s.so.1", ["GCC_14.1.0"]), "GCC_14.1.0")):
            files = good_files()
            files[window_bundle.PROGRAM] = (elf(window_bundle.PROGRAM, (LIBC,), [need]), True)
            self.refused(self.zipped(files), pattern)

    def test_search_paths_and_needs_are_held_to_the_bundle(self):
        program = window_bundle.PROGRAM
        for data, pattern in ((elf(program, rpath="/opt"), "has a DT_RPATH"),
                              (elf(program, runpath_value="/usr/lib"), "DT_RUNPATH is /usr/lib"),
                              (elf(program, ("libgone.so.1",)), "libgone.so.1, which is neither")):
            files = good_files()
            files[program] = (data, True)
            self.refused(self.zipped(files), pattern)

    def test_webkit_must_name_only_its_relative_library_folder(self):
        webkit = f"usr/lib/{window_bundle.WEBKIT_LIBRARY}"
        for payload, pattern in ((WEBKIT_DATA + b"\0/usr/lib/x86_64-linux-gnu\0",
                                  "still names /usr/lib/x86_64-linux-gnu"),
                                 (WEBKIT_DATA + b"\0/usr/share/new-thing\0",
                                  r"added \['/usr/share/new-thing'\]"),
                                 (WEBKIT_DATA.replace(window_bundle.WEBKIT_RELATIVE_PREFIX, b"x", 1),
                                  "2 times, not 3")):
            files = good_files()
            files[webkit] = (elf(webkit, (LIBC, "libX11.so.6"), payload=payload), False)
            self.refused(self.zipped(files), pattern)

    def test_required_files_and_the_file_chooser_schema(self):
        files = good_files()
        files[window_bundle.COMPILED_SCHEMAS] = (b"GVariant without it", False)
        self.refused(self.zipped(files), "lack org.gtk.Settings.FileChooser")
        files = good_files()
        del files[f"{HELPERS}/WebKitNetworkProcess"]
        self.refused(self.zipped(files), f"lacks {HELPERS}/WebKitNetworkProcess")
        files = good_files()
        del files[window_bundle.IM_CACHE]
        self.refused(self.zipped(files), "GTK_IM_MODULE_FILE names .*, which the bundle lacks")

    def test_the_zip_must_hold_exactly_the_manifests_regular_files(self):
        files = good_files()
        self.refused(self.zipped(files, extra={"usr/lib/unlisted.so": b"x"}),
                     "entries are not the manifest's files")
        self.refused(self.zipped(files, link="usr/lib/link.so"), "is no regular file")
        manifest = manifest_of(files)
        manifest["files"][0]["sha256"] = "0" * 64
        self.refused(self.zipped(files, manifest), "does not hold what the manifest lists")
        manifest = manifest_of(files)
        manifest["environment"].append({"name": "LD_PRELOAD", "path": "usr/lib"})
        self.refused(self.zipped(files, manifest), "LD_PRELOAD is not the bundle's")
        manifest = manifest_of(files)
        manifest["schema"] = 2
        self.refused(self.zipped(files, manifest), "schema is 2")


if __name__ == "__main__":
    unittest.main()
