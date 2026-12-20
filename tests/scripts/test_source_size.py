import contextlib
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts"))
import lint


class SourceSizeTests(unittest.TestCase):
    def root_with_baseline(self, directory, baseline):
        root = pathlib.Path(directory)
        path = root / lint.SIZE_BASELINE
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(baseline), encoding="utf-8")
        return root

    def test_legacy_files_keep_each_reduction_and_retire_at_the_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            name = "tests/engine/Legacy.cpp"
            root = self.root_with_baseline(directory, {name: 1002})
            path = root / name
            path.parent.mkdir(parents=True)
            path.write_text("a\n" * 1002, encoding="utf-8")
            self.assertEqual(lint.source_size_findings(root), [])
            path.write_text("a\n" * 1001, encoding="utf-8")
            self.assertIn("Lower", lint.source_size_findings(root)[0])
            self.root_with_baseline(directory, {name: 1001})
            self.assertEqual(lint.source_size_findings(root), [])
            path.write_text("a\n" * 1002, encoding="utf-8")
            self.assertIn("limit 1001", lint.source_size_findings(root)[0])
            path.write_text("a\n" * 1000, encoding="utf-8")
            self.assertIn("Remove", lint.source_size_findings(root)[0])
            path.unlink()
            self.assertIn("Remove", lint.source_size_findings(root)[0])
            self.root_with_baseline(directory, {})
            self.assertEqual(lint.source_size_findings(root), [])

    def test_non_utf8_source_still_obeys_the_line_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.root_with_baseline(directory, {})
            source = root / "src/Legacy.rc.in"
            source.parent.mkdir()
            source.write_bytes(b"\x96\r\n" * 1000)
            self.assertEqual(lint.source_size_findings(root), [])
            with source.open("ab") as stream:
                stream.write(b"\x96")
            self.assertEqual(lint.source_size_findings(root),
                             ["src/Legacy.rc.in has 1001 lines (limit 1000)"])

    def test_repository_fits_baseline(self):
        self.assertEqual(lint.source_size_findings(lint.ROOT), [])

    def test_count_includes_the_last_line_without_a_newline(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.root_with_baseline(directory, {})
            paths = [
                root / "src/game/scenes/PlayScene.h",
                root / "src/game/scenes/PlayScene.cpp",
                root / "src/game/scenes/ConsoleStageFacade.cpp",
                root / "src/game/scenes/play/phase/Arrival.cpp",
                root / "tests/game/scenes/play/phase/ArrivalTests.cpp",
                root / "src/game/players/SceneryStepCorrection.cpp",
                root / "src/engine/net/iroh/src/lib.rs",
                root / "src/launcher/ui/play.js",
                root / "tests/scripts/test_world.py",
                root / "tests/engine/other/OtherTests.cpp",
            ]
            for path in paths:
                path.parent.mkdir(exist_ok=True, parents=True)
                path.write_text("a\n" * 1000, encoding="utf-8")
            self.assertEqual(lint.source_size_findings(root), [])
            for path in paths:
                with path.open("a", encoding="utf-8") as source:
                    source.write("b")
            findings = lint.source_size_findings(root)
            self.assertEqual(len(findings), len(paths))
            for path in paths:
                self.assertTrue(any(path.relative_to(root).as_posix() in line and "1001" in line
                                    for line in findings))

    def test_full_and_changed_lint_both_reject_a_large_play_header(self):
        with mock.patch.object(lint, "source_size_findings", return_value=["too large"]):
            for args in ([], ["--changed", "HEAD", "--quick"]):
                stderr = io.StringIO()
                with self.subTest(args=args), contextlib.redirect_stderr(stderr):
                    self.assertEqual(lint.main(args), 1)
                    self.assertIn("too large", stderr.getvalue())


if __name__ == "__main__":
    unittest.main()
