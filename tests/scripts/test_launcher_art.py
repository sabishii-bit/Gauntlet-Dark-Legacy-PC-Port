"""Hold the launcher's procedural art to its shipped bytes and authoring inputs."""
import ast
import contextlib
import copy
import hashlib
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "scripts" / "assets"
sys.path.insert(0, str(SCRIPTS))
import launcher_art  # noqa: E402

UI = ROOT / "src" / "launcher" / "ui"
MANIFEST = SCRIPTS / "launcher_art.json"
ZONES = SCRIPTS / "launcher_art_zones.json"
SHEET_GROUPS = {
    "w1", "w1_small", "w5", "w5_small", "w2", "w2_small",
    "w2_none", "w2_none_small", "w2_refused", "w2_refused_small",
    "w2_details", "w2_details_small",
}
ART_COUNT = 15
ART_BYTES = 2_271_270
POLYGON_POINTS = 433


def manifest():
    """The byte and pixel identities recorded before encoding the shipped art."""
    return json.loads(MANIFEST.read_text(encoding="utf-8"))


@contextlib.contextmanager
def authoring_fixture():
    """Give command-line tests their own art, manifest and stylesheet."""
    with tempfile.TemporaryDirectory() as temporary, contextlib.ExitStack() as patches:
        root = pathlib.Path(temporary)
        art = root / "art"
        art.mkdir()
        data = manifest()
        for entry in data["files"]:
            (art / entry["file"]).write_bytes(b"kept")
        record = root / "manifest.json"
        record.write_text(json.dumps(data), encoding="utf-8")
        outline = root / "outline.css"
        outline.write_text("kept outline", encoding="utf-8")
        for name, value in (("OUT", art), ("MANIFEST", record), ("OUTLINE", outline)):
            patches.enter_context(mock.patch.object(launcher_art, name, value))
        patches.enter_context(mock.patch.object(launcher_art, "load_requirements", return_value=[]))
        yield root, data


class ArtTests(unittest.TestCase):
    def test_every_art_file_is_in_the_manifest_with_its_hash(self):
        data = manifest()
        self.assertEqual(data["schema"], 1)
        self.assertEqual(data["seed"], 20261114)
        self.assertEqual(data["floor"], 0.21)
        self.assertEqual(data["libraries"], {
            "python": "3.13.1", "numpy": "2.5.4", "Pillow": "13.0.0",
        })
        entries = data["files"]
        self.assertEqual(len(entries), ART_COUNT)
        self.assertEqual(sum(entry["bytes"] for entry in entries), ART_BYTES)
        names = {entry["file"] for entry in entries}
        self.assertEqual(len(names), ART_COUNT)
        self.assertEqual(names, set(launcher_art.SHEETS) | {"lip.webp", "roll.webp", "marble.webp"})
        self.assertEqual(names, {path.name for path in (UI / "art").iterdir()})
        for entry in entries:
            with self.subTest(file=entry["file"]):
                raw = (UI / "art" / entry["file"]).read_bytes()
                self.assertEqual(len(raw), entry["bytes"])
                self.assertEqual(hashlib.sha256(raw).hexdigest(), entry["sha256"])
                self.assertRegex(entry["pixelsSha256"], r"^[0-9a-f]{64}$")
                self.assertEqual(len(entry["size"]), 2)
                self.assertTrue(all(type(n) is int and n > 0 for n in entry["size"]))
        self.assertEqual(set(data["stats"]), {
            name + ": luminance where words stand" for name in launcher_art.SHEETS
        })
        for stats in data["stats"].values():
            self.assertEqual(set(stats), {"min", "p1", "p5", "p50", "p95"})
            self.assertGreaterEqual(stats["min"], data["floor"] - launcher_art.FLOOR_SLACK)

    def test_no_rune_is_shipped_or_painted(self):
        for path in UI.rglob("*"):
            self.assertNotIn("rune", path.relative_to(UI).as_posix().lower())

        def check_keys(value):
            if isinstance(value, dict):
                for key, child in value.items():
                    self.assertNotIn("rune", key.lower())
                    check_keys(child)
            elif isinstance(value, list):
                for child in value:
                    check_keys(child)
            elif isinstance(value, str):
                self.assertNotIn("rune", value.lower())

        check_keys(manifest())
        source = (SCRIPTS / "launcher_art.py").read_text(encoding="utf-8")
        self.assertNotIn("rune", source.lower())
        for node in ast.walk(ast.parse(source)):
            if isinstance(node, (ast.FunctionDef, ast.ClassDef, ast.Name)):
                self.assertNotIn("rune", getattr(node, "name", getattr(node, "id", "")).lower())

    def test_the_outline_stylesheet_is_the_manifests_polygon(self):
        polygon = manifest()["clipPolygon"]
        self.assertEqual(len(polygon.split(",")), POLYGON_POINTS)
        for point in polygon.split(","):
            self.assertRegex(point.strip(), r"^-?\d+(?:\.\d+)?% -?\d+(?:\.\d+)?%$")
        # The dialog's veil takes the sheet's outline, so a later run keeps its clip too.
        expected = ".gdl-sheet, .gdl-veil { clip-path: polygon(" + polygon + "); }\n"
        # Exercise the authoring output without changing the embedded page's styles.
        with tempfile.TemporaryDirectory() as temporary:
            path = pathlib.Path(temporary) / "outline.css"
            launcher_art.write_outline(path, polygon)
            self.assertEqual(path.read_text(encoding="utf-8"), expected)
        self.assertEqual(launcher_art.OUTLINE.read_text(encoding="utf-8"), expected)

    def test_the_zones_are_whole_rows(self):
        data = json.loads(ZONES.read_text(encoding="utf-8"))
        self.assertEqual(data["schema"], 1)
        self.assertEqual(data["grid"], [360, 225])
        self.assertEqual(set(data["groups"]), SHEET_GROUPS)
        self.assertEqual(set(launcher_art.SHEETS.values()), SHEET_GROUPS)
        width, height = data["grid"]
        for name, rows in data["groups"].items():
            with self.subTest(group=name):
                self.assertEqual(len(rows), height)
                for runs in rows:
                    self.assertTrue(runs)
                    self.assertTrue(all(type(run) is int and run >= 0 for run in runs))
                    self.assertTrue(all(run > 0 for run in runs[1:]))
                    self.assertEqual(sum(runs), width)

    def test_the_script_names_what_it_needs(self):
        with mock.patch("launcher_art.importlib.util.find_spec", return_value=None):
            missing = launcher_art.missing_requirements()
        self.assertEqual(missing, ["numpy==2.5.4", "Pillow==13.0.0"])
        source = (SCRIPTS / "launcher_art.py").read_text(encoding="utf-8")
        for requirement in missing:
            self.assertIn(requirement, ast.get_docstring(ast.parse(source)))

    def test_the_marble_tile_paints_as_shipped(self):
        missing = launcher_art.missing_requirements()
        if missing:
            self.skipTest("painter needs " + ", ".join(missing))
        expected = next(entry for entry in manifest()["files"] if entry["file"] == "marble.webp")
        with tempfile.TemporaryDirectory() as temporary:
            entry = launcher_art.paint_one("marble.webp", pathlib.Path(temporary))
        self.assertEqual(entry["pixelsSha256"], expected["pixelsSha256"])
        self.assertEqual(entry["size"], expected["size"])

    def test_usage_is_refused_before_loading_the_painter(self):
        for arguments in (["--unknown"], ["--only"], ["--only", "unknown"], ["--only", "../marble"]):
            with self.subTest(arguments=arguments), \
                    mock.patch.object(launcher_art, "load_requirements") as load, \
                    contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(launcher_art.main(arguments), 3)
                load.assert_not_called()

    def test_missing_packages_have_their_own_exit(self):
        with mock.patch("launcher_art.importlib.util.find_spec", return_value=None), \
                contextlib.redirect_stderr(io.StringIO()) as error:
            self.assertEqual(launcher_art.main(["--check"]), 2)
        self.assertIn("numpy==2.5.4", error.getvalue())
        self.assertIn("Pillow==13.0.0", error.getvalue())


    def test_check_names_every_difference_without_writing_the_sources(self):
        for changed in (False, True):
            with self.subTest(changed=changed), authoring_fixture() as (root, data):
                before = {path: (path.read_bytes(), path.stat().st_mtime_ns)
                          for path in root.rglob("*") if path.is_file()}
                painted = copy.deepcopy(data)
                entry = next(item for item in painted["files"] if item["file"] == "marble.webp")
                painted["files"] = [entry]
                painted["stats"] = {}
                if changed:
                    entry.update(size=[1, 2], bytes=1, sha256="a" * 64, pixelsSha256="b" * 64)
                destinations = []

                def paint(names, folder):
                    self.assertEqual(tuple(names), ("marble.webp",))
                    self.assertNotIn(root, folder.parents)
                    destinations.append(folder)
                    (folder / "marble.webp").write_bytes(b"temporary paint")
                    return painted

                with mock.patch.object(launcher_art, "paint", side_effect=paint), \
                        contextlib.redirect_stdout(io.StringIO()) as output:
                    code = launcher_art.main(["--only", "marble", "--check"])
                self.assertEqual(code, 1 if changed else 0)
                for folder in destinations:
                    self.assertFalse(folder.exists())
                self.assertEqual(before, {path: (path.read_bytes(), path.stat().st_mtime_ns)
                                          for path in root.rglob("*") if path.is_file()})
                if changed:
                    for field in ("size", "bytes", "sha256", "pixelsSha256"):
                        self.assertIn("marble.webp " + field + ":", output.getvalue())

    def test_a_partial_check_still_refuses_an_incomplete_manifest(self):
        with authoring_fixture() as (_, data):
            painted = copy.deepcopy(data)
            painted["files"] = [entry for entry in painted["files"] if entry["file"] == "marble.webp"]
            painted["stats"] = {}
            data["files"] = [entry for entry in data["files"] if entry["file"] != "lip.webp"]
            launcher_art.MANIFEST.write_text(json.dumps(data), encoding="utf-8")
            with mock.patch.object(launcher_art, "paint", return_value=painted), \
                    contextlib.redirect_stdout(io.StringIO()) as output:
                self.assertEqual(launcher_art.main(["--check", "--only", "marble"]), 1)
            self.assertIn("manifest: missing lip.webp", output.getvalue())

    def test_partial_authoring_preserves_every_other_image_and_its_stats(self):
        with authoring_fixture() as (_, data):
            painted = copy.deepcopy(data)
            painted["files"] = [entry for entry in painted["files"] if entry["file"] == "marble.webp"]
            painted["files"][0].update(bytes=1, sha256="a" * 64, pixelsSha256="b" * 64)
            painted["stats"] = {}

            def paint(names, folder):
                self.assertEqual(tuple(names), ("marble.webp",))
                self.assertEqual(folder, launcher_art.OUT)
                (folder / "marble.webp").write_bytes(b"x")
                return painted

            with mock.patch.object(launcher_art, "paint", side_effect=paint), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(launcher_art.main(["--only", "marble", "--only", "marble.webp"]), 0)
            saved = json.loads(launcher_art.MANIFEST.read_text(encoding="utf-8"))
            expected = copy.deepcopy(data)
            expected["files"] = [painted["files"][0] if entry["file"] == "marble.webp" else entry
                                 for entry in expected["files"]]
            self.assertEqual(saved, expected)
            self.assertEqual(launcher_art.OUTLINE.read_text(encoding="utf-8"),
                             launcher_art.outline_css(data["clipPolygon"]))
            for entry in data["files"]:
                self.assertEqual((launcher_art.OUT / entry["file"]).read_bytes(),
                                 b"x" if entry["file"] == "marble.webp" else b"kept")

    def test_partial_authoring_refuses_an_incomplete_manifest_before_painting(self):
        with authoring_fixture() as (_, data):
            data["files"].pop()
            launcher_art.MANIFEST.write_text(json.dumps(data), encoding="utf-8")
            with mock.patch.object(launcher_art, "paint") as paint, \
                    contextlib.redirect_stderr(io.StringIO()) as error:
                self.assertEqual(launcher_art.main(["--only", "marble"]), 1)
            paint.assert_not_called()
            self.assertIn("complete fifteen-image inventory", error.getvalue())


if __name__ == "__main__":
    unittest.main()
