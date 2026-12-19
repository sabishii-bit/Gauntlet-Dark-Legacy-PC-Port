from __future__ import annotations

import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import window_sources

TABLE = ("libgtk-3-0t64\t3.24.41-4ubuntu1.3\tgtk+3.0\t3.24.41-4ubuntu1.3\tUbuntu\n"
         "libgtk-3-common\t3.24.41-4ubuntu1.3\tgtk+3.0\t3.24.41-4ubuntu1.3\tUbuntu\n"
         "libsystemd0\t255.4-1ubuntu8.6\tsystemd\t1:255.4-1ubuntu8.6\tUbuntu\n")


def dsc_text(files) -> str:
    lines = ["Format: 3.0 (quilt)", "Source: example", "Checksums-Sha1:",
             *(f" {'0' * 40} {len(data)} {name}" for name, data in files),
             "Checksums-Sha256:",
             *(f" {hashlib.sha256(data).hexdigest()} {len(data)} {name}" for name, data in files),
             "Files:", *(f" {'0' * 32} {len(data)} {name}" for name, data in files)]
    return "\n".join(lines) + "\n"


class FakeLaunchpad:
    def __init__(self) -> None:
        self.served = {}
        self.asked = []
        for package in window_sources.source_packages(TABLE):
            files = [(f"{package.name}_{package.unversioned.split('-')[0]}.orig.tar.xz",
                      f"{package.name} upstream".encode()),
                     (f"{package.folder}.debian.tar.xz", f"{package.name} packaging".encode())]
            self.served[package.url(package.dsc)] = dsc_text(files).encode()
            for name, data in files:
                self.served[package.url(name)] = data

    def __call__(self, url: str, target: Path) -> None:
        self.asked.append(url)
        target.write_bytes(self.served[url])


class WindowSourcesTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def test_each_source_package_is_fetched_once_by_its_exact_version(self):
        fake = FakeLaunchpad()
        output = self.root / "sources"
        gathered = window_sources.gather_sources(TABLE, output, fake)
        self.assertEqual(gathered, [window_sources.SourcePackage("gtk+3.0", "3.24.41-4ubuntu1.3"),
                                    window_sources.SourcePackage("systemd", "1:255.4-1ubuntu8.6")])
        self.assertEqual(sorted(path.name for path in output.iterdir()),
                         ["CHANGES.txt", "gtk+3.0_3.24.41-4ubuntu1.3", "packages.txt",
                          "systemd_255.4-1ubuntu8.6"])
        self.assertEqual(sorted(path.name for path in (output / "systemd_255.4-1ubuntu8.6").iterdir()),
                         ["systemd_255.4-1ubuntu8.6.debian.tar.xz", "systemd_255.4-1ubuntu8.6.dsc",
                          "systemd_255.4.orig.tar.xz"])
        self.assertIn("https://launchpad.net/ubuntu/+archive/primary/+sourcefiles/gtk%2B3.0/"
                      "3.24.41-4ubuntu1.3/gtk%2B3.0_3.24.41-4ubuntu1.3.dsc", fake.asked)
        self.assertIn("/+sourcefiles/systemd/1%3A255.4-1ubuntu8.6/systemd_255.4-1ubuntu8.6.dsc",
                      "".join(fake.asked))
        self.assertEqual((output / "packages.txt").read_bytes(), TABLE.encode("utf-8"))
        self.assertEqual((output / "CHANGES.txt").read_bytes(),
                         window_sources.CHANGES_TEXT.encode("utf-8"))
        self.assertIn("RUNPATH", window_sources.CHANGES_TEXT)

    def test_a_file_that_differs_from_its_description_is_refused(self):
        fake = FakeLaunchpad()
        package = window_sources.SourcePackage("systemd", "1:255.4-1ubuntu8.6")
        fake.served[package.url("systemd_255.4.orig.tar.xz")] = b"changed"
        with self.assertRaisesRegex(window_sources.SourcesError, "differs from what"):
            window_sources.gather_sources(TABLE, self.root / "sources", fake)

    def test_a_table_without_sources_and_a_description_without_files_are_refused(self):
        with self.assertRaisesRegex(window_sources.SourcesError, "line 1"):
            window_sources.source_packages("libgtk-3-0t64\t3.24\n")
        with self.assertRaisesRegex(window_sources.SourcesError, "names no package"):
            window_sources.source_packages("")
        with self.assertRaisesRegex(window_sources.SourcesError, "names no file"):
            window_sources.dsc_files("Format: 3.0 (quilt)\nFiles:\n abc 1 a.tar.xz\n")
        with self.assertRaisesRegex(window_sources.SourcesError, "unreadable"):
            window_sources.dsc_files("Checksums-Sha256:\n nothex 1 a.tar.xz\n")

    def test_the_table_is_read_from_the_licences_zip(self):
        licences = self.root / "licenses.zip"
        with zipfile.ZipFile(licences, "w") as archive:
            archive.writestr("licenses/launcher/linux/packages.txt", TABLE)
        self.assertEqual(window_sources.licences_table(licences), TABLE)
        with zipfile.ZipFile(licences, "w") as archive:
            archive.writestr("licenses/project.txt", "project")
        with self.assertRaisesRegex(window_sources.SourcesError, "carries no"):
            window_sources.licences_table(licences)


if __name__ == "__main__":
    unittest.main()
