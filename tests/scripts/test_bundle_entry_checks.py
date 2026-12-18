from __future__ import annotations

import json
from pathlib import Path
import sys
import tempfile
import unittest
import unittest.mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
sys.path.insert(0, str(ROOT / "tests" / "scripts"))
import bundle_entry_checks
import entry_file
import payload
import window_bundle
from elf_fixtures import elf_image


class BundleEntryChecksTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.window = self.root / "gdl-launcher"
        self.window.write_bytes(elf_image(["libwebkit2gtk-4.1.so.0", "libc.so.6"]))
        self.loaders = self.root / "loaders.cache"
        self.loaders.write_text('"/usr/lib/x86_64-linux-gnu/loader.so"\n', encoding="utf-8")

    def test_the_synthetic_bundle_carries_the_window_and_the_hosts_caches(self):
        caches = ((window_bundle.PIXBUF_CACHE, self.loaders),
                  (window_bundle.IM_CACHE, self.root / "absent.cache"))
        bundle = bundle_entry_checks.synthetic_bundle(self.window, self.root / "staging", caches)
        with zipfile.ZipFile(bundle) as archive:
            self.assertEqual(sorted(archive.namelist()),
                             sorted([window_bundle.MANIFEST, window_bundle.PROGRAM,
                                     window_bundle.PIXBUF_CACHE, window_bundle.IM_CACHE]))
            self.assertEqual(archive.read(window_bundle.PIXBUF_CACHE), self.loaders.read_bytes())
            self.assertEqual(archive.read(window_bundle.IM_CACHE), b"")
            manifest = json.loads(archive.read(window_bundle.MANIFEST))
        self.assertEqual(manifest["program"], window_bundle.PROGRAM)
        self.assertEqual([entry["path"] for entry in manifest["files"] if entry["program"]],
                         [window_bundle.PROGRAM])

    def test_the_pass_places_the_bundle_twice_from_a_bundled_member(self):
        headless = self.root / "gdl-launcher-headless"
        headless.write_bytes(elf_image(["libc.so.6"]))
        runtime = self.root / payload.RUNTIME_SECTION
        runtime.write_bytes(b"PK runtime")
        cache = self.root / "cache"
        runs = []

        def run(program: Path, report: str, wanted) -> None:
            runs.append((program, report, wanted))
            unpacked = Path(wanted[0][1]["path"])
            (unpacked / window_bundle.PROGRAM).parent.mkdir(parents=True, exist_ok=True)
            (unpacked / window_bundle.PROGRAM).write_bytes(b"program")

        with unittest.mock.patch.object(entry_file, "check_entry_sections") as checked:
            bundle_entry_checks.bundled_pass(
                headless, self.window, runtime, self.root / "check", "member", "1.0.1-beta",
                cache, "io.github.sabishii-bit.gdl-launcher", run,
                lambda placement, path: [(placement, {"path": str(path)})])
        member = self.root / "check" / "bundle" / "member"
        found = payload.read_sections(member)
        self.assertEqual([section.name for section in found.sections],
                         [payload.WINDOW_BUNDLE_SECTION, payload.RUNTIME_SECTION])
        bundle = self.root / "check" / "bundle" / window_bundle.BUNDLE_ZIP
        unpacked = cache / "io.github.sabishii-bit.gdl-launcher" / "bin" / "window" / (
            entry_file.file_digest(bundle))
        self.assertEqual([(program, report, wanted[0][0]) for program, report, wanted in runs],
                         [(member, "bundle1.log", "copy written"),
                          (member, "bundle2.log", "copy reused")])
        self.assertEqual(runs[0][2][0][1]["path"], str(unpacked))
        checked.assert_called_once_with(member, "1.0.1-beta", bundle, runtime,
                                        payload.WINDOW_BUNDLE_SECTION)


if __name__ == "__main__":
    unittest.main()
