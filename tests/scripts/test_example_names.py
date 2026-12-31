import json
import pathlib
import re
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIST = "tests/scripts/data/addons/example_names.json"
WRITTEN_FOR_AUTHORS = "docs/api"
EXAMPLES = "docs/api/examples"
SOURCE_SUFFIXES = (".cpp", ".h")
PICTURES_AND_SOUNDS = (".png", ".wav")
OWN_SOURCE = "self"
REMARK = re.compile(r"//[^\n]*|/\*.*?\*/", re.DOTALL)
REFERENCE = re.compile(r"\b([a-z][a-z0-9-]*):((?:\w[\w/-]*#)?\w+)")


def listed_names(root: pathlib.Path) -> list[dict[str, str]]:
    return json.loads((root / LIST).read_text(encoding="utf-8"))["names"]


def uses(source: pathlib.Path, name: str) -> bool:
    thing = re.split("[:#]", name)[-1]
    return f'"{thing}"' in REMARK.sub("", source.read_text(encoding="utf-8"))


def list_findings(root: pathlib.Path) -> list[str]:
    findings = []
    rows = listed_names(root)
    names = [row["name"] for row in rows]
    if names != sorted(set(names)):
        findings.append("the names are not sorted, or one stands twice")
    for row in rows:
        name, file = row["name"], row["file"]
        if not REFERENCE.fullmatch(name):
            findings.append(f"{name} is no name of the game")
        path = pathlib.PurePosixPath(file)
        if path.parts[:1] != ("src",) or ".." in path.parts or "\\" in file \
                or path.suffix not in SOURCE_SUFFIXES:
            findings.append(f"{file} is no source of the game")
        elif not (root / path).is_file():
            findings.append(f"{file} is not there")
        elif not uses(root / path, name):
            findings.append(f"{file} does not use {name}")
    return findings


def strings_of(value: object) -> list[str]:
    if isinstance(value, str):
        return [value]
    if isinstance(value, dict):
        return [text for item in value.items() for part in item for text in strings_of(part)]
    if isinstance(value, list):
        return [text for item in value for text in strings_of(item)]
    return []


def text_of(path: pathlib.Path) -> str:
    text = path.read_text(encoding="utf-8")
    return "\n".join(strings_of(json.loads(text))) if path.suffix == ".json" else text


def names_written(root: pathlib.Path, folder: str) -> dict[str, set[str]]:
    written: dict[str, set[str]] = {}
    for path in sorted((root / folder).rglob("*")):
        if path.is_file() and path.suffix not in PICTURES_AND_SOUNDS:
            found = {match.group() for match in REFERENCE.finditer(text_of(path))
                     if match.group(1) != OWN_SOURCE}
            if found:
                written[path.relative_to(root).as_posix()] = found
    return written


def unlisted_names(root: pathlib.Path) -> list[str]:
    allowed = {row["name"] for row in listed_names(root)}
    return [f"{file}: {name}" for file, names in names_written(root, WRITTEN_FOR_AUTHORS).items()
            for name in sorted(names - allowed)]


class ExampleNameTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = pathlib.Path(scratch.name)
        self.write("src/game/Kinds.cpp", 'constexpr auto kKind = "WALKER";\n')

    def write(self, name: str, text: str) -> None:
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def allow(self, *rows: tuple[str, str]) -> None:
        self.write(LIST, json.dumps(
            {"format": 1, "names": [{"name": name, "file": file} for name, file in rows]}))

    def test_every_listed_name_stands_in_the_source_of_the_game_beside_it(self):
        self.assertNotEqual(listed_names(ROOT), [])
        self.assertEqual(list_findings(ROOT), [])

    def test_the_documentation_for_authors_names_only_what_is_listed(self):
        self.assertNotEqual(names_written(ROOT, EXAMPLES), {})
        self.assertEqual(unlisted_names(ROOT), [])

    def test_a_name_counts_only_where_a_source_of_the_game_uses_it(self):
        self.allow(("base:enemies#WALKER", "src/game/Kinds.cpp"))
        self.assertEqual(list_findings(self.root), [])
        self.allow(("base:enemies#WALK", "src/game/Kinds.cpp"))
        self.assertEqual(list_findings(self.root),
                         ["src/game/Kinds.cpp does not use base:enemies#WALK"])
        self.allow(("base:enemies#WALKER", "src/game/Gone.cpp"))
        self.assertEqual(list_findings(self.root), ["src/game/Gone.cpp is not there"])

    def test_a_remark_that_mentions_a_name_is_no_use_of_it(self):
        self.allow(("base:enemies#WALKER", "src/game/Kinds.cpp"))
        for text in ('int kind; ///< as the level names it ("WALKER")\n',
                     '/** The first kind\n * ("WALKER"). */\nint kind;\n'):
            with self.subTest(text=text):
                self.write("src/game/Kinds.cpp", text)
                self.assertEqual(list_findings(self.root),
                                 ["src/game/Kinds.cpp does not use base:enemies#WALKER"])

    def test_a_listed_file_lies_in_the_source_of_the_game(self):
        for file in ("tests/game/Kinds.cpp", "src/../tests/game/Kinds.cpp", "src/game/kinds.txt",
                     "src\\game\\Kinds.cpp", "/src/game/Kinds.cpp"):
            with self.subTest(file=file):
                self.write("tests/game/Kinds.cpp", '"WALKER"')
                self.write("src/game/kinds.txt", '"WALKER"')
                self.allow(("base:enemies#WALKER", file))
                self.assertEqual(list_findings(self.root), [f"{file} is no source of the game"])

    def test_the_list_is_sorted_and_holds_each_whole_name_once(self):
        walker = ("base:enemies#WALKER", "src/game/Kinds.cpp")
        level = ("base:WALKER", "src/game/Kinds.cpp")
        self.allow(level, walker)
        self.assertEqual(list_findings(self.root), [])
        for rows in ((walker, level), (walker, walker)):
            with self.subTest(rows=rows):
                self.allow(*rows)
                self.assertEqual(list_findings(self.root),
                                 ["the names are not sorted, or one stands twice"])
        self.allow(("WALKER", "src/game/Kinds.cpp"))
        self.assertEqual(list_findings(self.root), ["WALKER is no name of the game"])

    def test_a_name_is_found_wherever_a_file_for_authors_writes_it(self):
        self.allow(("base:enemies#WALKER", "src/game/Kinds.cpp"))
        texts = (("examples/one/addon.json", '{"palette":[{"ref":"base:enemies#RUNNER"}]}'),
                 ("examples/one/addon.json", '{"ref":"base\\u003aenemies#RUNNER"}'),
                 ("examples/one/shared/deep/stages.json", '{"levels":{"base:enemies#RUNNER":[]}}'),
                 ("examples/one/README.md", "It places `base:enemies#RUNNER`.\n"),
                 ("guide/lists.md", "See base:enemies#RUNNER, base:enemies#WALKER.\n"))
        for name, text in texts:
            with self.subTest(name=name, text=text):
                path = f"{WRITTEN_FOR_AUTHORS}/{name}"
                self.write(path, text)
                self.assertEqual(unlisted_names(self.root), [f"{path}: base:enemies#RUNNER"])
                (self.root / path).unlink()

    def test_a_level_and_a_name_of_an_expansion_are_names_too(self):
        self.allow()
        path = f"{WRITTEN_FOR_AUTHORS}/examples/one/stages.json"
        self.write(path, '{"levels":{"base:G9":[],"n64:G9":[]}}')
        self.assertEqual(unlisted_names(self.root), [f"{path}: base:G9", f"{path}: n64:G9"])

    def test_an_own_part_an_address_and_plain_text_are_no_names_of_the_game(self):
        self.allow()
        self.write(f"{WRITTEN_FOR_AUTHORS}/examples/one/addon.json",
                   '{"format":1,"id":"one","picture":"self:pictures#BANNER","list":"shared/a.json"}')
        self.write(f"{WRITTEN_FOR_AUTHORS}/guide/start.md",
                   "One thing: read https://example.org/page#PLACE first.\n")
        self.write(f"{WRITTEN_FOR_AUTHORS}/examples/one/banner.png", "base:G9")
        self.assertEqual(unlisted_names(self.root), [])


if __name__ == "__main__":
    unittest.main()
