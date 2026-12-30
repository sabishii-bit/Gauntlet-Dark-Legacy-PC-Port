import pathlib
import re
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
READER_FOLDER = "src/engine/addons/lane"
READER = "LaneTailBuilder"
ROOM_FOLDERS = ("src/game/netplay", "src/game/online", "src/game/rollback")
SOURCE_SUFFIXES = (".cpp", ".h")
READER_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"][^<">]*addons/lane/', re.MULTILINE)


def sources_of(root: pathlib.Path, folder: str) -> list[pathlib.Path]:
    return sorted(path for path in (root / folder).rglob("*") if path.suffix in SOURCE_SUFFIXES)


def reader_users(root: pathlib.Path) -> list[str]:
    users = []
    for folder in ROOM_FOLDERS:
        for path in sources_of(root, folder):
            text = path.read_text(encoding="utf-8")
            if READER_INCLUDE.search(text) or READER in text:
                users.append(path.relative_to(root).as_posix())
    return users


class LaneReaderUserTests(unittest.TestCase):
    def test_no_file_of_a_room_uses_the_reader_of_a_placement_tail(self):
        self.assertEqual(reader_users(ROOT), [])

    def test_the_reader_and_the_folders_of_a_room_are_there(self):
        self.assertTrue((ROOT / READER_FOLDER / f"{READER}.h").is_file())
        for folder in ROOM_FOLDERS:
            with self.subTest(folder=folder):
                self.assertTrue(sources_of(ROOT, folder))

    def test_a_use_is_found_in_each_folder_however_it_is_written(self):
        uses = ('#include "engine/addons/lane/LaneTail.h"\n',
                '#  include <engine/addons/lane/LaneTailBuilder.h>\n',
                '#include "../../engine/addons/lane/LaneTail.h"\n',
                "auto reading = gdl::LaneTailBuilder::read(line);\n")
        for folder in ROOM_FOLDERS:
            for name in ("Room.h", "deeper/Room.cpp"):
                for use in uses:
                    with self.subTest(folder=folder, name=name, use=use), \
                            tempfile.TemporaryDirectory() as scratch:
                        root = pathlib.Path(scratch)
                        path = root / folder / name
                        path.parent.mkdir(parents=True)
                        path.write_text("#pragma once\n" + use, encoding="utf-8")
                        self.assertEqual(reader_users(root), [f"{folder}/{name}"])

    def test_other_folders_and_other_includes_are_no_use(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = pathlib.Path(scratch)
            for name, text in (("src/game/scenes/Placing.cpp",
                                '#include "engine/addons/lane/LaneTailBuilder.h"\n'),
                               ("src/game/netplay/Room.cpp",
                                '#include "engine/addons/Finding.h"\n'),
                               ("src/game/rollback/notes.txt",
                                '#include "engine/addons/lane/LaneTail.h"\n')):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
            self.assertEqual(reader_users(root), [])


if __name__ == "__main__":
    unittest.main()
