#!/usr/bin/env python3
"""Write the fingerprints the launcher holds a GameCube disc's installed files to, from a trusted
extraction.

    python scripts/assets/gamecube_fingerprints.py [--tree <GUNE5D>] [--header <file>]
                                                   [--output <file>] [--check | --replace]

The tree is the player's own USA disc extracted, by default assets/GUNE5D: its Gauntlet and
carddemo folders hold the files an install copies. The disc's header is its sys/boot.bin, or the
file --header names: a boot.bin, or a plain image of the same disc, whose first bytes are its
header and which is read no further. A fingerprint is the SHA-256 of a file's disc path, "/" between its components in the letters the
tree stores, beside the SHA-256 of the file's bytes. The output, by default the launcher's copy in
src/launcher/crates/gdl-install/fingerprints, holds one set of those digests, for the revision the
header gives, and the identity of the disc they are for: no name, no size and no other byte of the
disc. --check compares them with the output instead of writing it, and --replace writes over an
output that is there already.
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import stat
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_TREE = ROOT / "assets" / "GUNE5D"
DEFAULT_OUTPUT = (ROOT / "src" / "launcher" / "crates" / "gdl-install" / "fingerprints"
                  / "gamecube-us.json")

# What the output is: its format, and the version of that format.
FORMAT = "gdl-gamecube-fingerprints"
FORMAT_VERSION = 1

# The disc's header as an extraction writes it, under the tree, and how much of it is read: through
# the place of the file table, as the launcher reads a disc's header.
BOOT_BIN = Path("sys", "boot.bin")
HEADER_LEN = 0x440

# The disc the fingerprints are for, by the header's fields: the USA game's ID at its start, the
# game's one disc, and the revisions the game was pressed as, 0 and 1.
GAME_ID = b"GUNE5D"
DISC_NUMBER_AT, DISC_NUMBER = 6, 0
REVISION_AT, MAX_REVISION = 7, 1

# The mark every GameCube disc's header carries, and where.
GAMECUBE_MARK_AT, GAMECUBE_MARK = 0x1C, bytes([0xC2, 0x33, 0x9F, 0x3D])

# The folders at the top of the disc whose files an install copies. The tree's own are found
# whatever their letter case, as the launcher finds the disc's, and keep the letters it stores.
KEPT_ROOTS = ("Gauntlet", "carddemo")

# The most files the kept folders may hold together. The launcher bounds a disc's entries under them
# by the same number, counting their folders as well, so a disc it reads never holds more files.
MAX_FILES = 10_000

# How many bytes of a file are hashed at a time.
HASH_BLOCK = 1 << 20


class Refused(Exception):
    """A tree the fingerprints cannot be taken from, or an output they cannot be written to."""


def io_refusal(path: Path, error: OSError) -> Refused:
    """The refusal of a failure to read or write `path`, which it names."""
    return Refused(f"{path}: {error.strerror or error}")


def is_link(info: os.stat_result) -> bool:
    """Whether what `info` describes, not followed, is a link of any kind: a symbolic link, or on
    Windows a junction or another reparse point."""
    return (stat.S_ISLNK(info.st_mode)
            or bool(getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT))


def entry_info(entry: os.DirEntry) -> os.stat_result:
    """What a folder's entry is, its links not followed."""
    try:
        return entry.stat(follow_symlinks=False)
    except OSError as error:
        raise io_refusal(Path(entry.path), error) from error


def listing(folder: Path) -> list[os.DirEntry]:
    """The entries of `folder`, by name."""
    try:
        with os.scandir(folder) as entries:
            return sorted(entries, key=lambda entry: entry.name)
    except OSError as error:
        raise io_refusal(folder, error) from error


def header_file(tree: Path, header: Path | None) -> Path:
    """The file whose first HEADER_LEN bytes are the disc's header: the one given, or else the
    tree's own sys/boot.bin, its folder reached through no link."""
    if header is not None:
        return header
    folder = tree / BOOT_BIN.parent
    try:
        info = folder.lstat()
    except OSError as error:
        raise io_refusal(folder, error) from error
    if is_link(info):
        raise Refused(f"{folder} is a link")
    if not stat.S_ISDIR(info.st_mode):
        raise Refused(f"{folder} is not a folder")
    return tree / BOOT_BIN


def disc_revision(path: Path) -> int:
    """The revision the disc header at the start of `path` gives, once the header is the USA
    disc's: a regular file of at least HEADER_LEN bytes, with the GameCube mark, the game's ID, its
    one disc's number and a revision the game was pressed as."""
    try:
        info = path.lstat()
    except OSError as error:
        raise io_refusal(path, error) from error
    if is_link(info):
        raise Refused(f"{path} is a link")
    if not stat.S_ISREG(info.st_mode):
        raise Refused(f"{path} is not a file")
    try:
        with path.open("rb") as stream:
            header = stream.read(HEADER_LEN)
    except OSError as error:
        raise io_refusal(path, error) from error
    if len(header) < HEADER_LEN:
        raise Refused(f"{path} is shorter than the {HEADER_LEN} bytes of a disc's header")
    if header[GAMECUBE_MARK_AT:GAMECUBE_MARK_AT + len(GAMECUBE_MARK)] != GAMECUBE_MARK:
        raise Refused(f"{path} is not a GameCube disc's header")
    if header[:len(GAME_ID)] != GAME_ID:
        raise Refused(f"{path} is the header of another game than {GAME_ID.decode('ascii')}")
    if header[DISC_NUMBER_AT] != DISC_NUMBER:
        raise Refused(f"{path} is the header of disc {header[DISC_NUMBER_AT]}, not of the game's "
                      f"one disc, {DISC_NUMBER}")
    revision = header[REVISION_AT]
    if revision > MAX_REVISION:
        raise Refused(f"{path} is the header of revision {revision}, later than any the game was "
                      f"pressed as")
    return revision


def kept_roots(tree: Path) -> list[tuple[str, Path]]:
    """The tree's Gauntlet and carddemo folders, each with its name in the letters the tree
    stores."""
    entries = listing(tree)
    roots = []
    for root in KEPT_ROOTS:
        found = [entry for entry in entries
                 if entry.name.isascii() and entry.name.lower() == root.lower()]
        if not found:
            raise Refused(f"{tree} has no {root} folder")
        if len(found) > 1:
            raise Refused(f"{tree} has {len(found)} {root} folders, told apart by letter case "
                          f"alone")
        [entry] = found
        path = Path(entry.path)
        info = entry_info(entry)
        if is_link(info):
            raise Refused(f"{path} is a link")
        if not stat.S_ISDIR(info.st_mode):
            raise Refused(f"{path} is not a folder")
        roots.append((entry.name, path))
    return roots


def kept_files(tree: Path) -> list[tuple[str, Path]]:
    """Every regular file under the tree's kept folders: its disc path, "/" between components in
    the letters the tree stores, and where it lies. A link, a name outside ASCII, which no disc's
    name is, an entry that is neither a file nor a folder, and more than MAX_FILES files are
    refused before any file is read."""
    files = []
    folders = [(path, name) for name, path in kept_roots(tree)]
    while folders:
        folder, above = folders.pop()
        for entry in listing(folder):
            path = Path(entry.path)
            if not entry.name.isascii():
                raise Refused(f"{path} has a name outside ASCII, which no disc's file has")
            info = entry_info(entry)
            disc_path = f"{above}/{entry.name}"
            if is_link(info):
                raise Refused(f"{path} is a link")
            if stat.S_ISDIR(info.st_mode):
                folders.append((path, disc_path))
            elif stat.S_ISREG(info.st_mode):
                if len(files) == MAX_FILES:
                    raise Refused(f"{tree} holds more than {MAX_FILES} files in its "
                                  f"{' and '.join(KEPT_ROOTS)} folders")
                files.append((disc_path, path))
            else:
                raise Refused(f"{path} is neither a file nor a folder")
    return files


def file_digest(path: Path) -> str:
    """The SHA-256 of a file's bytes, read HASH_BLOCK bytes at a time."""
    digest = hashlib.sha256()
    try:
        with path.open("rb") as stream:
            for block in iter(lambda: stream.read(HASH_BLOCK), b""):
                digest.update(block)
    except OSError as error:
        raise io_refusal(path, error) from error
    return digest.hexdigest()


def path_digest(path: str) -> str:
    """The key a file's fingerprint is found by: the SHA-256 of its disc path."""
    return hashlib.sha256(path.encode("ascii")).hexdigest()


def fingerprints_of(tree: Path, header: Path | None = None) -> dict:
    """The output for a tree: its format, the disc it is for, and one set, of the revision of the
    header (the tree's own unless one is given), holding a fingerprint for each kept file in the
    order of their keys."""
    revision = disc_revision(header_file(tree, header))
    files = kept_files(tree)
    if not files:
        raise Refused(f"{tree} holds no file in its {' and '.join(KEPT_ROOTS)} folders")
    rows = sorted(({"pathSha256": path_digest(disc_path), "sha256": file_digest(path)}
                   for disc_path, path in files), key=lambda row: row["pathSha256"])
    return {"format": FORMAT, "version": FORMAT_VERSION, "gameId": GAME_ID.decode("ascii"),
            "discNumber": DISC_NUMBER, "sets": [{"revision": revision, "files": rows}]}


def rendered(document: dict) -> bytes:
    """The output's bytes: indented JSON in ASCII, ending in a newline, LF on every system."""
    return (json.dumps(document, indent=2) + "\n").encode("ascii")


def matches(output: Path, data: bytes) -> bool:
    """Whether the output holds exactly `data`; an output that is not there does not."""
    try:
        with output.open("rb") as stream:
            return stream.read(len(data) + 1) == data
    except (FileNotFoundError, NotADirectoryError):
        return False
    except OSError as error:
        raise io_refusal(output, error) from error


def make_folder(folder: Path) -> None:
    """Makes the output's folder, and its parents, where they are not there yet."""
    try:
        folder.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise io_refusal(folder, error) from error


def create(output: Path, data: bytes) -> bool:
    """Writes `data` into a new output, or returns False where an output is there already. A write
    that fails leaves no output."""
    try:
        stream = output.open("xb")
    except FileExistsError:
        return False
    except OSError as error:
        raise io_refusal(output, error) from error
    try:
        with stream:
            stream.write(data)
    except OSError as error:
        with contextlib.suppress(OSError):
            output.unlink()
        raise io_refusal(output, error) from error
    return True


def replace(output: Path, data: bytes) -> None:
    """Writes `data` into a new file beside the output, which then takes the output's place, so
    that the output is never seen half written."""
    try:
        handle, name = tempfile.mkstemp(prefix=f".{output.name}.", dir=output.parent)
    except OSError as error:
        raise io_refusal(output.parent, error) from error
    temporary = Path(name)
    try:
        with os.fdopen(handle, "wb") as stream:
            stream.write(data)
        os.replace(temporary, output)
    except OSError as error:
        with contextlib.suppress(OSError):
            temporary.unlink()
        raise io_refusal(output, error) from error


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE,
                        help="a trusted USA disc extracted (default: assets/GUNE5D)")
    parser.add_argument("--header", type=Path,
                        help="the disc's header: a boot.bin, or a plain image of the disc, read "
                             f"only as far as its first {HEADER_LEN:#x} bytes (default: the "
                             "tree's sys/boot.bin)")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT,
                        help="the fingerprint file (default: the launcher's copy)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true",
                      help="compare the fingerprints with the output instead of writing it")
    mode.add_argument("--replace", action="store_true",
                      help="write over an output that is there already")
    args = parser.parse_args(argv)
    try:
        document = fingerprints_of(args.tree, args.header)
        data = rendered(document)
        count = len(document["sets"][0]["files"])
        if args.check:
            if not matches(args.output, data):
                print(f"fingerprints differ: {args.output}", file=sys.stderr)
                return 1
            print(f"The {count} fingerprints in {args.output} are current")
            return 0
        make_folder(args.output.parent)
        if args.replace:
            replace(args.output, data)
        elif not create(args.output, data):
            print(f"fingerprints exist already: {args.output}; pass --replace", file=sys.stderr)
            return 1
    except Refused as error:
        print(f"fingerprints refused: {error}", file=sys.stderr)
        return 1
    print(f"Wrote {count} fingerprints to {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
