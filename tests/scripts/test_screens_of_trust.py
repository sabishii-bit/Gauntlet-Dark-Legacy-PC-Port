import pathlib
import re
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PAGE = "src/game/menu/AddonPageFacade"
PAGE_FOLDER = "src/game/menu/addons"
SOURCE_SUFFIXES = (".cpp", ".h")

REPLACEABLE_FACES = re.compile(r"TextPainter|BitmapFont|MenuFont|TextureSet|FONT32")
INCLUDE = r'^[ \t]*#[ \t]*include[ \t]*[<"]'
ROOM_INCLUDE = re.compile(INCLUDE + r'(?:[^<">\n]*/)?online/', re.MULTILINE)
AUTHOR_INCLUDE = re.compile(
    INCLUDE + r'(?:[^<">\n]*/)?'
    r'(?:MountedAddon|AcceptedPackage|PackageManifest|ManifestBuilder)\.h[>"]', re.MULTILINE)
TEXT = re.compile(r'"(?:\\.|[^"\\\n])*"')
PACKAGE_MEMBER = re.compile(r"\bmounted\b")


def faults_of(text: str) -> set:
    faults = set()
    if REPLACEABLE_FACES.search(text):
        faults.add("a face that a player or an add-on can replace")
    if ROOM_INCLUDE.search(text):
        faults.add("a header of the rooms")
    if AUTHOR_INCLUDE.search(text):
        faults.add("a header that brings what an author wrote")
    if PACKAGE_MEMBER.search(TEXT.sub('""', text)):
        faults.add("the package behind a row")
    return faults


def sources_of(root: pathlib.Path) -> list:
    page = [root / (PAGE + suffix) for suffix in SOURCE_SUFFIXES]
    folder = (path for path in (root / PAGE_FOLDER).rglob("*") if path.suffix in SOURCE_SUFFIXES)
    return sorted([path for path in page if path.is_file()] + list(folder))


def faults_in(root: pathlib.Path) -> dict:
    found = {path.relative_to(root).as_posix(): faults_of(path.read_text(encoding="utf-8"))
             for path in sources_of(root)}
    return {name: faults for name, faults in found.items() if faults}


class ScreenOfTrustTests(unittest.TestCase):
    def test_the_page_of_add_ons_keeps_to_its_own_face_and_to_the_id(self):
        self.assertEqual(faults_in(ROOT), {})

    def test_the_sources_of_the_page_are_there(self):
        names = {path.relative_to(ROOT).as_posix() for path in sources_of(ROOT)}
        self.assertLessEqual({PAGE + ".h", PAGE + ".cpp", PAGE_FOLDER + "/AddonPageRowBuilder.cpp",
                              PAGE_FOLDER + "/AddonPageLayout.h"}, names)

    def test_the_headers_that_bring_an_author_are_named_as_they_are(self):
        for name in ("store/MountedAddon.h", "package/AcceptedPackage.h",
                     "package/PackageManifest.h", "package/ManifestBuilder.h"):
            with self.subTest(name=name):
                self.assertTrue((ROOT / "src/engine/addons" / name).is_file())
                self.assertTrue(faults_of(f'#include "engine/addons/{name}"\n'))

    def test_a_fault_is_found_however_it_is_written(self):
        for text in ("TextPainter m_painter;\n",
                     "const gdl::BitmapFont& font;\n",
                     '#include "game/widgets/MenuFont.h"\n',
                     "TextureSet textures;\n",
                     'textures.find("FONT32");\n',
                     '#include "game/online/NetplayMenu.h"\n',
                     '  #  include "../online/NetplayMenu.h"\n',
                     "#include <game/online/NetplayMenu.h>\n",
                     '#include "engine/addons/store/MountedAddon.h"\n',
                     '#include "../package/PackageManifest.h"\n',
                     '#include "ManifestBuilder.h"\n',
                     "const auto& package = *row.mounted;\n",
                     "const auto* package = row.mounted.get();\n",
                     "auto package = row->mounted;\n",
                     "auto package = row . mounted;\n",
                     "std::ranges::find(rows, package, &AddonRow::mounted);\n"):
            with self.subTest(text=text):
                self.assertEqual(len(faults_of(text)), 1)

    def test_what_the_page_needs_is_no_fault(self):
        for text in ("row.state == AddonRowState::Mounted\n",
                     'plain(AddonPageWord::Mounted, "addons.state.mounted", 12)\n',
                     '#include "engine/addons/store/MountedAddonList.h"\n',
                     '#include "engine/ui/SystemTextFlyweight.h"\n',
                     "std::shared_ptr<const MountedAddonList> list;\n"):
            with self.subTest(text=text):
                self.assertEqual(faults_of(text), set())

    def test_every_source_of_the_page_is_read(self):
        for name in (PAGE + ".h", PAGE + ".cpp", PAGE_FOLDER + "/Row.h",
                     PAGE_FOLDER + "/deeper/Row.cpp"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as scratch:
                root = pathlib.Path(scratch)
                path = root / name
                path.parent.mkdir(parents=True)
                path.write_text("auto package = *row.mounted;\n", encoding="utf-8")
                self.assertEqual(list(faults_in(root)), [name])


if __name__ == "__main__":
    unittest.main()
