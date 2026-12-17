"""The GameCube fingerprints are written from an extraction's disc header and its Gauntlet and
carddemo files, as hashes only; synthetic trees of the launcher's icon disc, no game data.

The golden, tests/scripts/data/launcher/gamecube-fingerprints.json, is what the script writes for
the icon disc's extraction, never written by hand. After a change to the script's output or to
the disc, write it again with

    python tests/scripts/test_gamecube_fingerprints.py --write
"""

from __future__ import annotations

import contextlib
import errno
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "assets"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gamecube_fingerprints
from launcher_fixtures import FOLDER_KIND, FST_EXTENT_AT, FST_ROW_LEN, icon_iso

# The disc the launcher's install tests install, whose extraction the golden is taken from.
ICON_ISO = icon_iso()

# The fingerprints the script writes for the icon disc's extraction, which the launcher's reader
# of them is held to.
GOLDEN_PATH = ROOT / "tests" / "scripts" / "data" / "launcher" / "gamecube-fingerprints.json"

# What the output holds before its sets, in its order, and what each set holds.
HEADER = {"format": "gdl-gamecube-fingerprints", "version": 1, "gameId": "GUNE5D",
          "discNumber": 0}
SET_KEYS = ["revision", "files"]

# The icon disc's files under Gauntlet and carddemo, by their disc paths, and the revision its
# header gives. Its Gauntlet/EMPTY folder holds no file.
ICON_FILES = ["Gauntlet/PDATA/WAR.WAD", "Gauntlet/WDATA/TOWER.WAD", "carddemo/icon.tpl"]
ICON_REVISION = 1

# How much of a disc's start an extraction writes as sys/boot.bin: its header, through the place
# of its file table.
HEADER_LEN = 0x440


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def disc_entries(image: bytes) -> list[tuple[PurePosixPath, bool, int, int]]:
    table_at, table_len = struct.unpack_from(">II", image, FST_EXTENT_AT)
    table = image[table_at:table_at + table_len]
    count = struct.unpack_from(">III", table)[2]
    names_at = count * FST_ROW_LEN
    folders = [(count, PurePosixPath())]
    entries = []
    for index in range(1, count):
        while index >= folders[-1][0]:
            folders.pop()
        field, offset, size = struct.unpack_from(">III", table, index * FST_ROW_LEN)
        kind, name_offset = divmod(field, FOLDER_KIND)
        name_at = names_at + name_offset
        path = folders[-1][1] / table[name_at:table.index(b"\0", name_at)].decode("ascii")
        if kind:
            folders.append((size, path))
        entries.append((path, bool(kind), offset, size))
    return entries


def disc_files(image: bytes) -> dict[str, bytes]:
    """The bytes of every file of a disc's Gauntlet and carddemo trees, by disc path, where the
    disc's file table places them."""
    return {path.as_posix(): image[offset:offset + size]
            for path, folder, offset, size in disc_entries(image) if not folder}


def extracted_tree(folder: Path, image: bytes = ICON_ISO) -> Path:
    """`image`'s disc as an extraction lays it out, in a new folder under `folder`: the first
    HEADER_LEN bytes of the disc as sys/boot.bin, and every folder and file of its Gauntlet and
    carddemo trees where its disc path puts it."""
    tree = Path(tempfile.mkdtemp(prefix="tree", dir=folder))
    (tree / "sys").mkdir()
    (tree / "sys" / "boot.bin").write_bytes(image[:HEADER_LEN])
    for path, is_folder, offset, size in disc_entries(image):
        target = tree.joinpath(*path.parts)
        if is_folder:
            target.mkdir()
        else:
            target.write_bytes(image[offset:offset + size])
    return tree


def write_over_header(offset: int, data: bytes):
    """A change to a tree that writes `data` over its disc header at `offset`."""
    def change(tree: Path) -> None:
        path = tree / "sys" / "boot.bin"
        header = bytearray(path.read_bytes())
        header[offset:offset + len(data)] = data
        path.write_bytes(header)
    return change


# Disc headers of another disc than the USA one, by what each is, with what the refusal says.
HEADER_CHANGES = [
    ("no GameCube mark", 0x1C, bytes(4), "is not a GameCube disc's header"),
    ("a GameCube mark a byte off at its end", 0x1F, b"\x3c", "is not a GameCube disc's header"),
    ("another game", 0, b"GLGE5D", "of another game than GUNE5D"),
    ("the game of another region", 3, b"P", "of another game than GUNE5D"),
    ("the game of another publisher", 4, b"01", "of another game than GUNE5D"),
    ("another of the game's discs", 6, b"\x01", "of disc 1, not of the game's one disc, 0"),
    ("a revision the game was not pressed as", 7, b"\x02",
     "of revision 2, later than any the game was pressed as"),
]


def remove(name: str):
    """A change to a tree that removes what lies at its path `name`."""
    def change(tree: Path) -> None:
        path = tree / name
        if path.is_dir():
            shutil.rmtree(path)
        else:
            path.unlink()
    return change


def file_in_place_of(name: str):
    """A change to a tree that puts an empty file where its folder `name` was."""
    def change(tree: Path) -> None:
        shutil.rmtree(tree / name)
        (tree / name).write_bytes(b"")
    return change


def folder_in_place_of(name: str):
    """A change to a tree that puts an empty folder where its file `name` was."""
    def change(tree: Path) -> None:
        (tree / name).unlink()
        (tree / name).mkdir()
    return change


def cut_header(tree: Path) -> None:
    """Cuts a tree's disc header a byte short of HEADER_LEN."""
    path = tree / "sys" / "boot.bin"
    path.write_bytes(path.read_bytes()[:HEADER_LEN - 1])


def empty_kept_folders(tree: Path) -> None:
    """Leaves a tree's Gauntlet and carddemo folders there but holding nothing."""
    for name in ("Gauntlet", "carddemo"):
        shutil.rmtree(tree / name)
        (tree / name).mkdir()


def add_file(name: str):
    """A change to a tree that adds an empty file at its path `name`."""
    return lambda tree: (tree / name).write_bytes(b"")


# A file whose name no disc's file has: one outside ASCII.
NOT_ASCII = "Gauntlet/PDATA/WAR\u00c9.WAD"


# Trees no extraction of the USA disc gives, by what is wrong with each, with the path the refusal
# names and what it says.
TREE_CHANGES = [
    ("no disc header", "sys/boot.bin", "", remove("sys/boot.bin")),
    ("no disc header's folder", "sys", "", remove("sys")),
    ("a disc header's folder that is a file", "sys", "is not a folder", file_in_place_of("sys")),
    ("a disc header a byte short", "sys/boot.bin",
     f"is shorter than the {HEADER_LEN} bytes of a disc's header", cut_header),
    ("a disc header that is a folder", "sys/boot.bin", "is not a file",
     folder_in_place_of("sys/boot.bin")),
    ("no Gauntlet folder", "", "has no Gauntlet folder", remove("Gauntlet")),
    ("no carddemo folder", "", "has no carddemo folder", remove("carddemo")),
    ("a Gauntlet that is a file", "Gauntlet", "is not a folder", file_in_place_of("Gauntlet")),
    ("a carddemo that is a file", "carddemo", "is not a folder", file_in_place_of("carddemo")),
    ("no file in the kept folders", "", "holds no file in its Gauntlet and carddemo folders",
     empty_kept_folders),
    ("a name outside ASCII", NOT_ASCII, "has a name outside ASCII, which no disc's file has",
     add_file(NOT_ASCII)),
]


class FailingWrites:
    """A file opened for writing whose every write fails, as on a full disk."""

    def __init__(self, stream):
        self.stream = stream

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stream.close()

    def write(self, data: bytes) -> int:
        raise OSError(errno.ENOSPC, "No space left on device")


def written_golden() -> bytes:
    """What the script writes for the icon disc's extraction, the golden's bytes."""
    with tempfile.TemporaryDirectory() as scratch:
        tree = extracted_tree(Path(scratch))
        return gamecube_fingerprints.rendered(gamecube_fingerprints.fingerprints_of(tree))


class FingerprintTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.golden = GOLDEN_PATH.read_bytes()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tree = extracted_tree(self.root)
        # In a folder of its own, which the first write makes.
        self.output = self.root / "fingerprints" / "gamecube.json"

    def run_script(self, *arguments: str, tree: Path | None = None,
                   output: Path | None = None) -> tuple[int, str, str]:
        """Runs the script on a tree and an output, the test's own unless given, with `arguments`
        after them: its exit code, and what it printed to stdout and to stderr."""
        printed, errors = io.StringIO(), io.StringIO()
        arguments = ["--tree", str(tree or self.tree), "--output", str(output or self.output),
                     *arguments]
        with contextlib.redirect_stdout(printed), contextlib.redirect_stderr(errors):
            code = gamecube_fingerprints.main(arguments)
        return code, printed.getvalue(), errors.getvalue()

    def assert_refused(self, result: tuple[int, str, str], *named: str) -> None:
        """Checks that a run refused, naming what it is given, and wrote nothing."""
        code, printed, errors = result
        self.assertEqual((code, printed), (1, ""))
        self.assertTrue(errors.startswith("fingerprints refused: "), errors)
        for text in named:
            self.assertIn(text, errors)
        self.assertFalse(self.output.parent.exists())

    def link_or_skip(self, link: Path, target: Path) -> None:
        """Makes `link` a symbolic link to `target`, or skips where this system makes none."""
        try:
            os.symlink(target, link, target_is_directory=target.is_dir())
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"this system makes no symbolic link here: {error}")

    def test_writes_one_set_of_the_discs_kept_files(self):
        self.assertEqual(self.run_script(), (0, f"Wrote 3 fingerprints to {self.output}\n", ""))
        document = json.loads(self.output.read_text(encoding="ascii"))
        self.assertEqual(list(document), [*HEADER, "sets"])
        self.assertEqual({key: document[key] for key in HEADER}, HEADER)
        [disc_set] = document["sets"]
        self.assertEqual(list(disc_set), SET_KEYS)
        self.assertEqual(disc_set["revision"], ICON_REVISION)
        # Every file of the disc's kept trees, each by its disc path and the bytes the disc holds,
        # and nothing for the folder that holds none.
        files = disc_files(ICON_ISO)
        self.assertEqual(sorted(files), ICON_FILES)
        self.assertEqual(list((self.tree / "Gauntlet" / "EMPTY").iterdir()), [])
        rows = disc_set["files"]
        self.assertEqual([list(row) for row in rows], [["pathSha256", "sha256"]] * len(rows))
        self.assertEqual(sorted((row["pathSha256"], row["sha256"]) for row in rows),
                         sorted((sha256(path.encode("ascii")), sha256(data))
                                for path, data in files.items()))
        keys = [row["pathSha256"] for row in rows]
        self.assertEqual(keys, sorted(keys))
        self.assertEqual(self.output.read_bytes(), self.golden)

    def test_writes_hashes_only(self):
        self.assertEqual(self.run_script()[0], 0)
        text = self.output.read_text(encoding="ascii")
        paths = [path.relative_to(self.tree).as_posix() for path in self.tree.rglob("*")]
        self.assertIn("Gauntlet/PDATA/WAR.WAD", paths)
        for name in {*paths, *(part for path in paths for part in path.split("/"))}:
            with self.subTest(name=name):
                self.assertNotIn(name, text)
        self.assertNotIn('"size"', text)
        [disc_set] = json.loads(text)["sets"]
        self.assertTrue(disc_set["files"])
        for row in disc_set["files"]:
            self.assertEqual(set(row), {"pathSha256", "sha256"})
            for digest in row.values():
                self.assertRegex(digest, "^[0-9a-f]{64}$")

    def test_takes_the_revision_the_header_gives(self):
        write_over_header(7, b"\x00")(self.tree)
        self.assertEqual(self.run_script()[0], 0)
        document = json.loads(self.output.read_text(encoding="ascii"))
        [disc_set] = document["sets"]
        self.assertEqual(disc_set["revision"], 0)
        [golden_set] = json.loads(self.golden)["sets"]
        self.assertEqual(disc_set["files"], golden_set["files"])

    def test_reads_the_header_alone_of_a_longer_boot_area(self):
        with (self.tree / "sys" / "boot.bin").open("ab") as stream:
            stream.write(b"\xff" * 16)
        self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.output.read_bytes(), self.golden)

    def test_refuses_another_disc_by_its_header(self):
        for change, offset, data, says in HEADER_CHANGES:
            with self.subTest(change=change):
                tree = extracted_tree(self.root)
                write_over_header(offset, data)(tree)
                self.assert_refused(self.run_script(tree=tree), str(tree / "sys" / "boot.bin"),
                                    says)

    def test_refuses_a_tree_no_extraction_of_the_disc_gives(self):
        for name, named, says, change in TREE_CHANGES:
            with self.subTest(tree=name):
                tree = extracted_tree(self.root)
                change(tree)
                self.assert_refused(self.run_script(tree=tree), str(tree / named), says)
        with self.subTest(tree="not there"):
            missing = self.root / "missing"
            self.assert_refused(self.run_script(tree=missing), str(missing))

    def test_refuses_a_link(self):
        outside = self.root / "outside"
        outside.mkdir()
        (outside / "WAR.WAD").write_bytes(b"A" * 16 + bytes(16))
        (outside / "boot.bin").write_bytes((self.tree / "sys" / "boot.bin").read_bytes())
        cases = [("a file", "Gauntlet/PDATA/WAR.WAD", outside / "WAR.WAD"),
                 ("a folder", "Gauntlet/PDATA", outside),
                 ("a kept folder", "carddemo", outside),
                 ("the disc header", "sys/boot.bin", outside / "boot.bin"),
                 ("the disc header's folder", "sys", outside)]
        for name, linked, target in cases:
            with self.subTest(link=name):
                tree = extracted_tree(self.root)
                remove(linked)(tree)
                self.link_or_skip(tree / linked, target)
                self.assert_refused(self.run_script(tree=tree), f"{tree / linked} is a link")

    @unittest.skipUnless(os.name == "nt", "junctions are Windows' own links")
    def test_refuses_a_junction(self):
        import _winapi  # Windows' own API module, which makes junctions without privileges

        outside = self.root / "outside"
        outside.mkdir()
        (outside / "WAR.WAD").write_bytes(b"A" * 16 + bytes(16))
        (outside / "boot.bin").write_bytes((self.tree / "sys" / "boot.bin").read_bytes())
        for linked in ("Gauntlet/PDATA", "Gauntlet", "carddemo", "sys"):
            with self.subTest(junction=linked):
                tree = extracted_tree(self.root)
                remove(linked)(tree)
                _winapi.CreateJunction(str(outside), str(tree / linked))
                self.assert_refused(self.run_script(tree=tree), f"{tree / linked} is a link")
                # Removing the tree removes the junction, never what it leads to.
                shutil.rmtree(tree)
                self.assertTrue((outside / "WAR.WAD").is_file())

    @unittest.skipUnless(hasattr(os, "mkfifo"), "this system makes no named pipe in a folder")
    def test_refuses_an_entry_that_is_neither_file_nor_folder(self):
        for name, says in (("Gauntlet/PDATA/PIPE", "is neither a file nor a folder"),
                           ("sys/boot.bin", "is not a file")):
            with self.subTest(pipe=name):
                tree = extracted_tree(self.root)
                if (tree / name).exists():
                    (tree / name).unlink()
                os.mkfifo(tree / name)
                # A pipe is refused unopened, which a read of it would wait on for ever.
                self.assert_refused(self.run_script(tree=tree), str(tree / name), says)

    def test_refuses_more_than_the_most_files_before_reading_any(self):
        with mock.patch.object(gamecube_fingerprints, "MAX_FILES", len(ICON_FILES) - 1), \
                mock.patch.object(gamecube_fingerprints, "file_digest") as digest:
            self.assert_refused(self.run_script(), str(self.tree),
                                f"holds more than {len(ICON_FILES) - 1} files in its Gauntlet "
                                "and carddemo folders")
        digest.assert_not_called()
        # As many as the most are read.
        with mock.patch.object(gamecube_fingerprints, "MAX_FILES", len(ICON_FILES)):
            self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.output.read_bytes(), self.golden)
        self.assertEqual(gamecube_fingerprints.MAX_FILES, 10_000)

    def test_keys_each_file_by_the_letters_the_tree_stores(self):
        # Renamed through another name, which a system that folds letter case needs.
        for old, new in (("Gauntlet", "GAUNTLET"), ("GAUNTLET/PDATA", "GAUNTLET/pdata"),
                         ("carddemo", "CardDemo")):
            (self.tree / old).rename(self.tree / f"{new}.moving")
            (self.tree / f"{new}.moving").rename(self.tree / new)
        self.assertEqual(self.run_script()[0], 0)
        [disc_set] = json.loads(self.output.read_text(encoding="ascii"))["sets"]
        self.assertEqual(sorted(row["pathSha256"] for row in disc_set["files"]),
                         sorted(sha256(path.encode("ascii")) for path in
                                ["GAUNTLET/pdata/WAR.WAD", "GAUNTLET/WDATA/TOWER.WAD",
                                 "CardDemo/icon.tpl"]))

    def test_refuses_two_kept_folders_told_apart_by_letter_case_alone(self):
        try:
            (self.tree / "GAUNTLET").mkdir()
        except FileExistsError:
            self.skipTest("this file system folds letter case")
        self.assert_refused(self.run_script(), str(self.tree),
                            "has 2 Gauntlet folders, told apart by letter case alone")

    def test_hashes_a_file_a_block_at_a_time(self):
        self.assertEqual(gamecube_fingerprints.HASH_BLOCK, 1 << 20)
        kept = [self.tree / name for name in ("Gauntlet", "carddemo")]
        reads = {}
        opened = Path.open

        def opening(path, mode="r", *arguments, **options):
            stream = opened(path, mode, *arguments, **options)
            if not any(folder in path.parents for folder in kept):
                return stream
            sizes = reads.setdefault(path.relative_to(self.tree).as_posix(), [])
            read = stream.read

            def recorded(size=-1):
                sizes.append(size)
                return read(size)

            stream.read = recorded
            return stream

        # Blocks shorter than every file still give each file's whole digest, each read bounded.
        with mock.patch.object(gamecube_fingerprints, "HASH_BLOCK", 5), \
                mock.patch.object(Path, "open", opening):
            self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.output.read_bytes(), self.golden)
        self.assertEqual(sorted(reads), ICON_FILES)
        for name, sizes in reads.items():
            with self.subTest(file=name):
                self.assertEqual(set(sizes), {5})
        # The icon, 192 bytes, took a read per block and one more to find its end.
        self.assertEqual(len(reads["carddemo/icon.tpl"]),
                         (self.tree / "carddemo" / "icon.tpl").stat().st_size // 5 + 2)

    def test_reads_the_header_a_file_names_and_nothing_else_of_it(self):
        # An extraction that kept no sys folder, with the header read from the disc's own image,
        # gives the same fingerprints; so does a boot.bin elsewhere.
        image = self.root / "disc.iso"
        image.write_bytes(ICON_ISO)
        boot = self.root / "boot.bin"
        boot.write_bytes(ICON_ISO[:HEADER_LEN])
        remove("sys")(self.tree)
        opened = Path.open
        sizes = []

        def opening(path, mode="r", *arguments, **options):
            stream = opened(path, mode, *arguments, **options)
            if path == image:
                read = stream.read
                stream.read = lambda size=-1: sizes.append(size) or read(size)
            return stream

        for header in (image, boot):
            with self.subTest(header=header.name):
                with mock.patch.object(Path, "open", opening):
                    self.assertEqual(self.run_script("--header", str(header), "--replace"),
                                     (0, f"Wrote 3 fingerprints to {self.output}\n", ""))
                self.assertEqual(self.output.read_bytes(), self.golden)
                self.assertEqual(self.run_script("--header", str(header), "--check")[0], 0)
        # The image's header alone was read.
        self.assertEqual(sizes, [HEADER_LEN])

    def test_a_header_a_file_names_wins_over_the_trees_own(self):
        boot = self.root / "boot.bin"
        boot.write_bytes(ICON_ISO[:HEADER_LEN])
        write_over_header(0, b"GLGE5D")(self.tree)
        self.assertEqual(self.run_script("--header", str(boot))[0], 0)
        self.assertEqual(self.output.read_bytes(), self.golden)

    def test_refuses_a_header_a_file_names_that_is_not_the_discs(self):
        outside = self.root / "outside"
        outside.mkdir()
        cases = [("missing", lambda path: None, ""),
                 ("a byte short", lambda path: path.write_bytes(ICON_ISO[:HEADER_LEN - 1]),
                  f"is shorter than the {HEADER_LEN} bytes of a disc's header"),
                 ("a folder", lambda path: path.mkdir(), "is not a file"),
                 ("another game's", lambda path: path.write_bytes(
                     b"GLGE5D" + ICON_ISO[6:HEADER_LEN]), "of another game than GUNE5D")]
        for name, make, says in cases:
            with self.subTest(header=name):
                header = outside / f"{name}.bin"
                make(header)
                self.assert_refused(self.run_script("--header", str(header)), str(header), says)
        target = outside / "boot.bin"
        target.write_bytes(ICON_ISO[:HEADER_LEN])
        link = outside / "linked.bin"
        self.link_or_skip(link, target)
        self.assert_refused(self.run_script("--header", str(link)), f"{link} is a link")

    def test_refuses_an_existing_file_unless_replace(self):
        self.output.parent.mkdir()
        self.output.write_bytes(b"older\n")
        self.assertEqual(self.run_script(),
                         (1, "", f"fingerprints exist already: {self.output}; pass --replace\n"))
        self.assertEqual(self.output.read_bytes(), b"older\n")
        self.assertEqual(self.run_script("--replace"),
                         (0, f"Wrote 3 fingerprints to {self.output}\n", ""))
        self.assertEqual(self.output.read_bytes(), self.golden)
        # Nothing is left of the file the new fingerprints were written into first.
        self.assertEqual(list(self.output.parent.iterdir()), [self.output])
        self.assertEqual(self.run_script("--replace")[0], 0)
        self.assertEqual(self.output.read_bytes(), self.golden)

    def test_replace_puts_a_new_file_beside_the_output_in_its_place(self):
        self.output.parent.mkdir()
        self.output.write_bytes(b"older\n")
        moves = []
        move = os.replace

        def recorded(source, target):
            moves.append((Path(source), Path(target), Path(source).read_bytes()))
            move(source, target)

        with mock.patch.object(gamecube_fingerprints.os, "replace", recorded):
            self.assertEqual(self.run_script("--replace")[0], 0)
        # The fingerprints were written whole into a new file beside the output, which then took
        # the output's name.
        [(source, target, data)] = moves
        self.assertEqual((source.parent, target, data),
                         (self.output.parent, self.output, self.golden))
        self.assertTrue(source.name.startswith(f".{self.output.name}."), source.name)
        self.assertEqual(self.output.read_bytes(), self.golden)

    def test_a_failed_write_leaves_the_output_as_it_was(self):
        output = self.output
        opened = Path.open

        def opening(path, mode="r", *arguments, **options):
            stream = opened(path, mode, *arguments, **options)
            return FailingWrites(stream) if path == output and "x" in mode else stream

        with self.subTest(output="new"):
            with mock.patch.object(Path, "open", opening):
                code, printed, errors = self.run_script()
            self.assertEqual((code, printed), (1, ""))
            self.assertEqual(errors, f"fingerprints refused: {output}: No space left on device\n")
            # The output whose write began is gone again.
            self.assertEqual(list(output.parent.iterdir()), [])
        with self.subTest(output="replaced"):
            output.write_bytes(b"older\n")
            denied = OSError(errno.EACCES, "Permission denied")
            with mock.patch.object(gamecube_fingerprints.os, "replace", side_effect=denied):
                code, printed, errors = self.run_script("--replace")
            self.assertEqual((code, printed), (1, ""))
            self.assertEqual(errors, f"fingerprints refused: {output}: Permission denied\n")
            # The output is as it was, and the file the fingerprints went into first is gone.
            self.assertEqual(output.read_bytes(), b"older\n")
            self.assertEqual(list(output.parent.iterdir()), [output])

    def test_check_reports_equal_and_different(self):
        differ = (1, "", f"fingerprints differ: {self.output}\n")
        self.assertEqual(self.run_script("--check"), differ)
        # A check writes nothing, not even the output's folder.
        self.assertFalse(self.output.parent.exists())
        self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.run_script("--check"),
                         (0, f"The 3 fingerprints in {self.output} are current\n", ""))
        with self.subTest(tree="a changed byte"):
            path = self.tree / "Gauntlet" / "WDATA" / "TOWER.WAD"
            data = path.read_bytes()
            path.write_bytes(bytes([data[0] ^ 1]) + data[1:])
            self.assertEqual(self.run_script("--check"), differ)
            self.assertEqual(self.output.read_bytes(), self.golden)
            path.write_bytes(data)
            self.assertEqual(self.run_script("--check")[0], 0)
        golden = self.golden
        key = json.loads(golden)["sets"][0]["files"][0]["pathSha256"].encode("ascii")
        changed = bytearray(golden)
        changed[golden.index(key)] ^= 1
        for name, data in [("a changed byte", bytes(changed)), ("a byte more", golden + b"\n"),
                           ("a byte less", golden[:-1]), ("nothing", b"")]:
            with self.subTest(output=name):
                self.output.write_bytes(data)
                self.assertEqual(self.run_script("--check"), differ)
                self.assertEqual(self.output.read_bytes(), data)
        with self.subTest(output="under a file"):
            output = self.output / "gamecube.json"
            self.assertEqual(self.run_script("--check", output=output),
                             (1, "", f"fingerprints differ: {output}\n"))

    def test_makes_the_output_folder(self):
        output = self.root / "a" / "b" / "fingerprints.json"
        self.assertEqual(self.run_script(output=output),
                         (0, f"Wrote 3 fingerprints to {output}\n", ""))
        self.assertEqual(output.read_bytes(), self.golden)

    def test_a_failed_write_is_a_refusal(self):
        folder = self.root / "taken"
        folder.write_bytes(b"")
        output = folder / "fingerprints.json"
        for arguments in [(), ("--replace",)]:
            with self.subTest(arguments=arguments):
                code, printed, errors = self.run_script(*arguments, output=output)
                self.assertEqual((code, printed), (1, ""))
                self.assertTrue(errors.startswith(f"fingerprints refused: {folder}: "), errors)
                self.assertEqual(folder.read_bytes(), b"")

    def test_output_is_lf_ascii_json_ending_in_a_newline(self):
        self.assertEqual(self.run_script()[0], 0)
        data = self.output.read_bytes()
        self.assertTrue(data.isascii())
        self.assertNotIn(b"\r", data)
        self.assertTrue(data.endswith(b"}\n"))
        self.assertFalse(data.endswith(b"\n\n"))
        self.assertEqual(data, (json.dumps(json.loads(data), indent=2) + "\n").encode("ascii"))

    def test_defaults_are_the_extracted_disc_and_the_launchers_copy(self):
        self.assertEqual(gamecube_fingerprints.DEFAULT_TREE, ROOT / "assets" / "GUNE5D")
        self.assertEqual(gamecube_fingerprints.DEFAULT_OUTPUT,
                         ROOT / "src" / "launcher" / "crates" / "gdl-install" / "fingerprints"
                         / "gamecube-us.json")


if __name__ == "__main__":
    if sys.argv[1:] == ["--write"]:
        GOLDEN_PATH.write_bytes(written_golden())
        print(f"Wrote {GOLDEN_PATH}")
    else:
        unittest.main()
