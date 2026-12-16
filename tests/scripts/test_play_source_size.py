import contextlib
import io
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts"))
import lint


class PlaySourceSizeTests(unittest.TestCase):
    def test_play_files_fit(self):
        self.assertEqual(lint.play_size_findings(lint.ROOT), [])

    def test_count_includes_the_last_line_without_a_newline(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            paths = [
                root / "src/game/scenes/PlayScene.h",
                root / "src/game/scenes/PlayScene.cpp",
                root / "src/game/scenes/ConsoleStage.cpp",
                root / "src/game/scenes/play/phase/Arrival.cpp",
                root / "tests/game/scenes/play/phase/ArrivalTests.cpp",
                root / "src/game/players/SceneryStepAdapter.cpp",
            ]
            for path in paths:
                path.parent.mkdir(exist_ok=True, parents=True)
                path.write_text("a\n" * 1000, encoding="utf-8")
            self.assertEqual(lint.play_size_findings(root), [])
            for path in paths:
                with path.open("a", encoding="utf-8") as source:
                    source.write("b")
            findings = lint.play_size_findings(root)
            self.assertEqual(len(findings), len(paths))
            for path in paths:
                self.assertTrue(any(str(path.relative_to(root)) in line and "1001" in line
                                    for line in findings))

    def test_full_and_changed_lint_both_reject_a_large_play_header(self):
        with mock.patch.object(lint, "play_size_findings", return_value=["too large"]):
            for args in ([], ["--changed", "HEAD", "--quick"]):
                stderr = io.StringIO()
                with self.subTest(args=args), contextlib.redirect_stderr(stderr):
                    self.assertEqual(lint.main(args), 1)
                    self.assertIn("too large", stderr.getvalue())


if __name__ == "__main__":
    unittest.main()
