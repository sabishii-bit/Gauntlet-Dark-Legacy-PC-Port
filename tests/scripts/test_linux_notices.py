from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import linux_notices
import window_bundle

OWNERS = {"/usr/lib/x86_64-linux-gnu/libgtk-3.so.0": "libgtk-3-0t64",
          "/usr/lib/x86_64-linux-gnu/libz.so.1": "zlib1g"}
POLICY = """Package files:
 500 http://archive.ubuntu.com/ubuntu noble-updates/main amd64 Packages
     release v=24.04,o=Ubuntu,a=noble-updates,n=noble,l=Ubuntu,c=main,b=amd64
"""


def answer(command):
    if command[:2] == ["dpkg-query", "-S"]:
        if command[2] not in OWNERS:
            raise subprocess.CalledProcessError(1, command)
        return f"{OWNERS[command[2]]}:amd64: {command[2]}\n"
    if command[:2] == ["dpkg-query", "-W"]:
        return f"2.0-1\t{command[-1]}-src\t2.0-1ubuntu1\n"
    if command == ["apt-cache", "policy"]:
        return POLICY
    return ("pkg:\n  Installed: 2.0-1\n  Version table:\n *** 2.0-1 500\n"
            "        500 http://archive.ubuntu.com/ubuntu noble-updates/main amd64 Packages\n")


class LinuxNoticesTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.docs = self.root / "doc"
        for package, text in (("libgtk-3-0t64", b"GTK notice\n"), ("zlib1g", b"zlib notice\n")):
            (self.docs / package).mkdir(parents=True)
            (self.docs / package / linux_notices.COPYRIGHT).write_bytes(text)

    def notices(self, sources):
        return linux_notices.bundle_notices(sources, self.root / "staging",
                                            window_bundle.UbuntuPackages(answer), self.docs)

    def test_each_package_has_its_notice_and_a_row_in_the_table(self):
        files = self.notices({
            window_bundle.PROGRAM: Path("/work/build/gdl-launcher"),
            "usr/lib/libgtk-3.so.0": Path("/lib/x86_64-linux-gnu/libgtk-3.so.0"),
            "usr/lib/libz.so.1": Path("/usr/lib/x86_64-linux-gnu/libz.so.1")})
        names = [name for _, name in files]
        self.assertEqual(names, ["licenses/launcher/linux/packages.txt",
                                 "licenses/launcher/linux/libgtk-3-0t64.txt",
                                 "licenses/launcher/linux/zlib1g.txt"])
        self.assertEqual(files[0][0].read_text(encoding="utf-8"),
                         "libgtk-3-0t64\t2.0-1\tlibgtk-3-0t64-src\t2.0-1ubuntu1\tUbuntu\n"
                         "zlib1g\t2.0-1\tzlib1g-src\t2.0-1ubuntu1\tUbuntu\n")
        self.assertEqual(files[2][0].read_bytes(), b"zlib notice\n")

    def test_an_unowned_file_and_a_package_without_a_notice_are_refused(self):
        with self.assertRaisesRegex(linux_notices.NoticesError, "libgone.so.1 belongs to no"):
            self.notices({"usr/lib/libgone.so.1": Path("/usr/lib/x86_64-linux-gnu/libgone.so.1")})
        (self.docs / "zlib1g" / linux_notices.COPYRIGHT).unlink()
        with self.assertRaisesRegex(linux_notices.NoticesError, "zlib1g has no"):
            self.notices({"usr/lib/libz.so.1": Path("/usr/lib/x86_64-linux-gnu/libz.so.1")})

    def test_a_long_notice_is_split_at_line_boundaries(self):
        lines = [b"%05d notice line\n" % number for number in range(10)]
        parts = linux_notices.notice_parts(b"".join(lines), limit=40)
        self.assertEqual(b"".join(parts), b"".join(lines))
        self.assertTrue(all(len(part) <= 40 and part.endswith(b"\n") for part in parts))
        self.assertEqual(len(parts), 5)
        self.assertEqual(linux_notices.notice_parts(b"short\n"), [b"short\n"])
        with self.assertRaisesRegex(linux_notices.NoticesError, "a notice line holds"):
            linux_notices.notice_parts(b"x" * 50, limit=40)
        (self.docs / "zlib1g" / linux_notices.COPYRIGHT).write_bytes(
            b"line\n" * (linux_notices.MAX_NOTICE_PART // 5 + 1))
        files = self.notices({"usr/lib/libz.so.1": Path("/usr/lib/x86_64-linux-gnu/libz.so.1")})
        self.assertEqual([name for _, name in files][1:],
                         ["licenses/launcher/linux/zlib1g.1.txt",
                          "licenses/launcher/linux/zlib1g.2.txt"])


if __name__ == "__main__":
    unittest.main()
