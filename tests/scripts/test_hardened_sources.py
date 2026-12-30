import pathlib
import re
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]

HARDENED_FOLDERS = {"src/engine/io/checked": "engine_checked_io",
                    "src/engine/addons/lane": "engine_addon_lane",
                    "src/engine/addons/package": "engine_addon_reader"}
STANDARD_HEADERS = {"array", "bit", "exception", "iterator", "limits", "new", "optional", "span",
                    "stdexcept", "string", "string_view", "utility", "vector"}
PROJECT_HEADERS = {"engine/core/Types.h"}
OUTSIDE_HEADERS = {
    "engine/io/Sha256.h": ("src/engine/io/checked/Sha256Adapter.h", {"update", "finish"}),
}
CONTAINER_MEMBERS = {"size", "empty", "at", "push_back", "emplace_back", "clear", "assign",
                     "reserve", "resize", "insert", "append", "has_value"}

CHECKED_VIEW = "src/engine/io/checked/CheckedBytesProxy.cpp"
BUFFER_FACTORY = "src/engine/io/checked/BoundedBufferFactory.cpp"
VIEW_MEMBERS_ON_THE_BYTES = {"CheckedBytesProxy", "size", "empty", "range"}
RANGE_BODY = ("{ if (count > m_bytes.size() || offset > m_bytes.size() - count) { "
              "throw CheckedAccessError(AccessFault::Range); } "
              "return m_bytes.subspan(offset, count); }")

SWITCHED_ON_CHECKS = {
    "bugprone-unchecked-optional-access",
    "cppcoreguidelines-pro-bounds-array-to-pointer-decay",
    "cppcoreguidelines-pro-bounds-constant-array-index",
    "cppcoreguidelines-pro-type-union-access",
    "misc-no-recursion",
}
ERROR_CHECKS = {
    "bugprone-implicit-widening-of-multiplication-result",
    "bugprone-narrowing-conversions",
    "cppcoreguidelines-avoid-c-arrays",
    "cppcoreguidelines-narrowing-conversions",
    "cppcoreguidelines-pro-bounds-array-to-pointer-decay",
    "cppcoreguidelines-pro-bounds-constant-array-index",
    "cppcoreguidelines-pro-bounds-pointer-arithmetic",
    "cppcoreguidelines-pro-type-const-cast",
    "cppcoreguidelines-pro-type-cstyle-cast",
    "cppcoreguidelines-pro-type-reinterpret-cast",
    "cppcoreguidelines-pro-type-union-access",
    "cppcoreguidelines-pro-type-vararg",
    "misc-no-recursion",
}

LEXEME = re.compile(
    r"""(?P<comment>//[^\n]*|/\*.*?\*/)
      | (?P<number>\b[0-9](?:'?[\w.])*)
      | (?P<raw>R"(?P<fence>[^()\\\s]{0,16})\(.*?\)(?P=fence)")
      | (?P<text>"(?:\\.|[^"\\\n])*")
      | (?P<character>'(?:\\.|[^'\\\n])+')
      | (?P<include>^[ \t]*\#[ \t]*include[ \t]*<[^>\n]*>)""",
    re.DOTALL | re.MULTILINE | re.VERBOSE)
INCLUDE = re.compile(r"^[ \t]*#[ \t]*(?:include\w*|import|embed)\b[ \t]*(.*?)[ \t]*$", re.MULTILINE)
DECLARED_FUNCTION = re.compile(r"[\w>&]\s+(\w+)\(")
MEMBER_CALL = re.compile(r"\.(\w+)(?:<[^;(){}]*>)?\(")
CAPTURES = re.compile(r"(?<![\w)\]}\"])\[[^\[\]]*\]")
PLACE = r"\w+(?:\.\w+)*"
APPENDED_RANGE = re.compile(
    rf"\b({PLACE})\.insert\(\s*\1\.end\(\),"
    rf"\s*(?!\1\.begin\()({PLACE})\.begin\(\),\s*\2\.end\(\)\s*\)")
INSERTED_RANGE = re.compile(
    rf"\(\s*({PLACE})\.begin\(\),\s*\1\.end\(\),\s*std::back_inserter\(")
PARAMETER = re.compile(r"(?:\w|\S>)&{0,2} +\w")
LIMIT = re.compile(r"(?:\w+::)*k[A-Z]\w*")

VIEW_MEMBER = re.compile(r"^(?:[\w:<>, ]+ )?CheckedBytesProxy::(\w+)\(.*?(?:\{\}|^\})$",
                         re.DOTALL | re.MULTILINE)

FORMS = {
    "subscript": r"[\w)\]}\"]\[",
    "raw access": r"\bdata\(|\bmem(?:cpy|move|set|cmp|chr)\b|\bstr(?:len|n?cpy|n?cat|n?cmp)\b",
    "cast or untyped value": r"\b(?:reinterpret_cast|const_cast|dynamic_cast|union|goto)\b"
                             r"|\bstd::(?:variant|any)\b",
    "unchecked member": r"\.(?:front|back|first|last|subspan|erase|substr)\("
                        r"|\b(?:pop_back|remove_prefix|remove_suffix)\b",
    "iterator": r"\bstd::(?:next|prev|advance|distance)\b",
    "search": r"\br?find(?:_\w+)?\(|\b(?:lower_bound|upper_bound|equal_range|min_element"
              r"|max_element|search|mismatch|adjacent_find)\(|\bstd::ranges::",
    "library parsing": r"\b(?:sto(?:i|l|ll|ul|ull|f|d|ld)|strto\w+|ato(?:i|l|ll|f)|from_chars"
                       r"|sscanf|setlocale|tolower|toupper|is(?:alnum|alpha|blank|cntrl|digit"
                       r"|graph|lower|print|punct|space|upper|xdigit))\b"
                       r"|\.value\(|\bstd::get(?:_if)?<",
    "throw": r"\bthrow\b(?!\s+CheckedAccessError\()",
    "assertion": r"\bGDL_(?:VERIFY|ASSERT|FATAL)\b",
    "unwindowed read": r"\bread(?:File|Exact|TextFile|U16LE|U32LE|U16BE|U32BE|S32LE)\b",
    "pointer": r"[\w>:]\*|\(\*\s*\w*\)\s*\(|->|\bnew\b|(?<!= )\bdelete\b|\bnullptr\b"
               r"|\bstd::(?:unique_ptr|shared_ptr|addressof)\b"
               r"|(?:[(,={?:]|\breturn)\s*&(?!&)\s*\w",
    "shared state": r"\bthread_local\b|\bstd::j?thread\b",
}
HEADER_BODY = r"\b(?:for|while|return)\b|\.at\("


def blanked(text: str, *kinds: str) -> str:
    def blank(match: re.Match) -> str:
        kind = match.lastgroup
        if kind not in kinds:
            return match.group()
        inside = re.sub(r"[^\n]", " ", match.group())
        return inside if kind in ("comment", "include") else f'"{inside[1:-1]}"'
    return LEXEME.sub(blank, text)


def without_comments(text: str) -> str:
    return blanked(text, "comment")


def code_of(text: str) -> str:
    return blanked(text, "comment", "raw", "text", "character", "include")


def statement_around(code: str, place: int) -> str:
    start = max(code.rfind(mark, 0, place) for mark in ";{}") + 1
    end = re.compile(r"[;{}]|\Z").search(code, place).start()
    return code[start:end]


def after_template(code: str, place: int) -> int:
    if code[place:place + 1] != "<":
        return place
    depth = 0
    for index in range(place, len(code)):
        depth += {"<": 1, ">": -1}.get(code[index], 0)
        if depth == 0:
            return index + 1
    return len(code)


def arguments_at(code: str, opening: int) -> list[str]:
    depth = 0
    found = [""]
    for mark in code[opening:]:
        if mark in ")]}":
            depth -= 1
            if depth == 0:
                break
        if mark == "," and depth == 1:
            found.append("")
        elif depth:
            found[-1] += mark
        if mark in "([{":
            depth += 1
    found = [" ".join(argument.split()) for argument in found]
    return found if any(found) else []


def is_parameter_list(arguments: list[str]) -> bool:
    return not arguments or PARAMETER.search(", ".join(arguments)) is not None


def raw_copies(code: str):
    for match in re.finditer(r"\bstd::(?:copy|copy_n|fill_n)\(", code):
        if "std::back_inserter(" not in statement_around(code, match.start()):
            yield match.start()


def partial_ranges(code: str):
    whole = INSERTED_RANGE.sub(
        lambda match: " " * len(match.group()),
        APPENDED_RANGE.sub(lambda match: " " * len(match.group()), code))
    for match in re.finditer(r"\bc?r?(?:begin|end)\(|\.insert\(", whole):
        yield match.start()


def unbounded_sizes(code: str):
    for match in re.finditer(r"\b(?:reserve|resize)\(", code):
        yield match.start()
    for match in re.finditer(r"\.(assign|append)\(", code):
        arguments = arguments_at(code, match.end() - 1)
        limited = match.group(1) == "assign" and LIMIT.fullmatch(arguments[0] if arguments else "")
        if len(arguments) > 1 and not limited:
            yield match.start()
    for match in re.finditer(r"\bstd::(vector|string)\b", code):
        opening = re.compile(r"(?: +\w+)?\(").match(code, after_template(code, match.end()))
        if not opening:
            continue
        arguments = arguments_at(code, opening.end() - 1)
        whole = len(arguments) == 1 and (match.group(1) == "string"
                                         or arguments[0].startswith("std::move("))
        if not whole and not is_parameter_list(arguments):
            yield match.start()


def lasting_values(code: str):
    for match in re.finditer(r"\bstatic\b", code):
        declaration = statement_around(code, match.start())
        plain = declaration
        while re.search(r"<[^<>]*>", plain):
            plain = re.sub(r"<[^<>]*>", "", plain)
        head = plain.partition("=")[0]
        function = "(" in head and is_parameter_list(arguments_at(head, head.index("(")))
        if not function and not re.search(r"\bconst(?:expr)?\b", head.partition("(")[0]):
            yield match.start()


STATEMENT_RULES = {
    "raw access": raw_copies,
    "iterator": partial_ranges,
    "unbounded size": unbounded_sizes,
    "shared state": lasting_values,
}
RULES = {*FORMS, *STATEMENT_RULES, "suppression", "include", "body in a header", "unlisted member",
         "outside function"}


def may_include(path: str, name: str) -> bool:
    if name.startswith("<"):
        return name.strip("<>") in STANDARD_HEADERS
    header = name.strip('"')
    if name != f'"{header}"':
        return False
    if header in OUTSIDE_HEADERS:
        return OUTSIDE_HEADERS[header][0] == path
    folder, _, _ = f"src/{header}".rpartition("/")
    return header in PROJECT_HEADERS or folder in HARDENED_FOLDERS and header.endswith(".h")


def unlisted_calls(path: str, code: str, declared: set[str]):
    listed = CONTAINER_MEMBERS | declared | {"begin", "end"}
    for header, (holder, members) in OUTSIDE_HEADERS.items():
        owner = pathlib.PurePosixPath(header).stem
        pattern = rf"\b{owner}\b"
        if path.rpartition(".")[0] == holder.rpartition(".")[0]:
            listed = listed | members
            pattern = rf"\b{owner}::(?!(?:{'|'.join(sorted(members))})\b)"
        for match in re.finditer(pattern, code):
            yield "outside function", match.start()
    for match in MEMBER_CALL.finditer(code):
        if match.group(1) not in listed and not (path, match.group(1)) == (CHECKED_VIEW, "subspan"):
            yield "unlisted member", match.start()


def broken_rules(path: str, text: str, declared: set[str]) -> set[tuple[int, str]]:
    code = code_of(text)
    places = [("suppression", match.start()) for match in re.finditer("NOLINT", text)]
    places += [("include", match.start()) for match in INCLUDE.finditer(without_comments(text))
               if not may_include(path, match.group(1))]
    places += unlisted_calls(path, code, declared)
    captured = CAPTURES.sub(lambda match: f"[{' ' * (len(match.group()) - 2)}]", code)
    for rule, form in FORMS.items():
        for match in re.finditer(form, captured):
            if (path, match.group()) != (CHECKED_VIEW, ".subspan("):
                places.append((rule, match.start()))
    for rule, places_in in STATEMENT_RULES.items():
        if (path, rule) != (BUFFER_FACTORY, "unbounded size"):
            places += [(rule, place) for place in places_in(code)]
    if path.endswith(".h"):
        places += [("body in a header", match.start()) for match in re.finditer(HEADER_BODY, code)]
    return {(text.count("\n", 0, place) + 1, rule) for rule, place in places}


def sources_of(root: pathlib.Path, folder: str) -> list[pathlib.Path]:
    return sorted(path for path in (root / folder).rglob("*") if path.suffix in (".h", ".cpp"))


def declared_functions(root: pathlib.Path) -> set[str]:
    return {name for folder in HARDENED_FOLDERS for path in sources_of(root, folder)
            if path.suffix == ".h"
            for name in DECLARED_FUNCTION.findall(code_of(path.read_text(encoding="utf-8")))}


def source_findings(root: pathlib.Path) -> list[str]:
    declared = declared_functions(root)
    findings = []
    for folder in HARDENED_FOLDERS:
        paths = sources_of(root, folder)
        if not paths:
            findings.append(f"{folder} holds no source")
        for path in paths:
            name = path.relative_to(root).as_posix()
            findings += [f"{name}:{line}: {rule}" for line, rule in
                         sorted(broken_rules(name, path.read_text(encoding="utf-8"), declared))]
    return findings


def view_findings(text: str) -> list[str]:
    code = code_of(text)
    members = {match.group(1): match for match in VIEW_MEMBER.finditer(code)}
    findings = [f"{name} is missing" for name in sorted(VIEW_MEMBERS_ON_THE_BYTES - set(members))]
    if "range" in members:
        body = members["range"].group()
        if " ".join(body[body.index("{"):].split()) != RANGE_BODY:
            findings.append("range does not compare first")
    if len(re.findall(r"\bsubspan\(", code)) != 1:
        findings.append("subspan stands more than once")
    on_the_bytes = [members[name].span() for name in VIEW_MEMBERS_ON_THE_BYTES & set(members)]
    if any(not any(start <= match.start() < end for start, end in on_the_bytes)
           for match in re.finditer(r"\bm_bytes\b", code)):
        findings.append("the bytes are named outside the comparison")
    for name in sorted(set(members) - VIEW_MEMBERS_ON_THE_BYTES):
        comparing = r"\brange\(" if name.endswith("EndianAt") else (
            r"\b(?:range|littleEndianAt|bigEndianAt)\(")
        body = members[name].group()
        if not re.search(comparing, body[body.index("{"):]):
            findings.append(f"{name} asks for no comparison")
    return findings


def view_users_outside(root: pathlib.Path) -> list[str]:
    include = re.compile(r'^[ \t]*#[ \t]*include[ \t]*["<](?:[^">\n]*/)?CheckedBytesProxy\.h[">]',
                         re.MULTILINE)
    return [path.relative_to(root).as_posix() for folder in ("src", "tools", "cmake")
            for path in sources_of(root, folder)
            if path.parent.relative_to(root).as_posix() not in HARDENED_FOLDERS
            and include.search(path.read_text(encoding="utf-8"))]


def listed_checks(profile: str, key: str) -> set[str]:
    match = re.search(rf"^{key}: >\n((?:  .*(?:\n|\Z))+)", profile, re.MULTILINE)
    return set(re.split(r"[\s,]+", match.group(1).strip())) if match else set()


def lint_profile_findings(root: pathlib.Path, folders) -> list[str]:
    findings = []
    profiles = {}
    for folder in folders:
        path = root / folder / ".clang-tidy"
        if not path.is_file():
            findings.append(f"{folder} has no lint profile")
            continue
        profile = profiles[folder] = path.read_text(encoding="utf-8")
        if not re.search(r"^InheritParentConfig: true$", profile, re.MULTILINE):
            findings.append(f"{folder} drops the project's profile")
        if "ExtraArgs" in profile:
            findings.append(f"{folder} cannot be cached")
        checks, errors = (listed_checks(profile, key) for key in ("Checks", "WarningsAsErrors"))
        if any(name.startswith("-") for name in checks | errors):
            findings.append(f"{folder} switches a check off")
        findings += [f"{folder} does not name {name}" for name in sorted(
            (SWITCHED_ON_CHECKS - checks) | (ERROR_CHECKS - errors))]
    if len(set(profiles.values())) > 1:
        findings.append("the lint profiles differ")
    return findings


READER = "src/engine/io/checked/SampleBuilder"
DECLARED = {"slice", "fault"}
BREACHES = {
    "subscript": ("u8 a = bytes[0];", "u8 a = rows()[0];", "u8 a = rows.at(0)[1];",
                  "u8 a = Row{1, 2}[0];", 'char a = "abc"[1];', "u8 values[4];"),
    "suppression": ("u8 a = 0; // NOLINT", "// NOLINTNEXTLINE(misc-no-recursion)",
                    "// NOLINTBEGIN(*)"),
    "include": ("#include <algorithm>", "#include <cstring>", "#include <map>",
                "#include <variant>", "#include <memory>", "#include <engine/core/Types.h>",
                '#include "vector"', '#include "engine/core/Expected.h"',
                '#include "engine/core/Log.h"', '#include "engine/io/ByteReader.h"',
                '#include "engine/io/File.h"', '#include "engine/io/Sha256.h"',
                '#include "formats/WorldFile.h"', '#include "nlohmann/json.hpp"',
                '#include "SampleBuilder.h"', '#include "engine/io/checked/deeper/Reader.h"',
                '#include "engine/io/checked/Table.inl"', "# include <cmath>",
                "#include GDL_HEADER"),
    "raw access": ("use(bytes.data());", "use(std::data(bytes));", "std::memcpy(a, b, 4);",
                   "memmove(a, b, 4);", "memset(a, 0, 4);", "strlen(a);",
                   "std::copy(a, b, out);", "std::copy_n(a, 4, out);", "std::fill_n(out, 4, 0);"),
    "cast or untyped value": ("reinterpret_cast<u32&>(a);", "const_cast<u8&>(a);",
                              "dynamic_cast<Row&>(a);", "union Word { u32 a; };", "goto done;",
                              "std::variant<u8, u16> a;", "std::any a;"),
    "unchecked member": ("a = b.front();", "a = b.back();", "a = b.first(4);", "a = b.last(4);",
                         "a = b.subspan(1, 2);", "b.pop_back();", "b.erase(a);",
                         "b.remove_prefix(1);", "b.remove_suffix(1);", "a = b.substr(1);"),
    "iterator": ("auto a = b.begin();", "auto a = b.end();", "auto a = std::begin(b);",
                 "auto a = b.cbegin();", "auto a = b.crend();",
                 "a.insert(a.begin(), b.begin(), b.end());",
                 "a.insert(a.end(), b.begin(), c.end());",
                 "a.insert(a.end(), a.begin(), a.end());",
                 "a.insert(a.end(), b.begin() + 1, b.end());", "a.insert(a.end(), count, 0);",
                 "a.insert(0, b);", "std::copy(b.begin() + 1, b.end(), std::back_inserter(a));",
                 "std::next(a);", "std::prev(a);", "std::advance(a, 1);", "std::distance(a, b);"),
    "search": ("b.find(a);", "b.rfind(a);", "std::find(a);", "find_if(a);",
               "b.find_first_of(a);", "b.find_last_not_of(a);", "std::lower_bound(a);",
               "std::upper_bound(a);", "std::equal_range(a);", "std::min_element(a);",
               "std::max_element(a);", "std::search(a);", "std::mismatch(a);",
               "std::adjacent_find(a);", "std::ranges::sort(a);"),
    "library parsing": ("std::stoi(a);", "std::stoull(a);", "std::stod(a);", "strtol(a);",
                        "std::strtod(a);", "atoi(a);", "std::from_chars(a);", "sscanf(a);",
                        "a = b.value();", "std::get<0>(a);", "std::get_if<0>(a);", "isalpha(a);",
                        "std::isdigit(a);", "std::tolower(a);", "toupper(a);", "setlocale(a);"),
    "throw": ("throw;", 'throw std::runtime_error("");', "throw fault;",
              "throw CheckedAccessErrorText(a);"),
    "assertion": ("GDL_VERIFY(a);", "GDL_ASSERT(a);", 'GDL_FATAL("");'),
    "body in a header": ("u8 a() { return 1; }", "void a() { for (;;) {} }",
                         "void a() { while (b) {} }", "u8 a = b.at(0);"),
    "unwindowed read": ("readFile(a);", "a.readExact(b);", "readTextFile(a);", "readU16LE(a);",
                        "readU32LE(a);", "readU16BE(a);", "readU32BE(a);", "readS32LE(a);"),
    "unbounded size": ("a.reserve(count);", "a.resize(count);", "a.reserve(kWindowBytes);",
                       "std::vector<u8> a(count);", "auto a = std::vector<u8>(count);",
                       "std::vector<std::array<u8, 32>> a(count);", "std::vector a(count, 0);",
                       "std::vector<u8> a(count + 1);", "std::vector<u8> a(b & c);",
                       "std::vector<u8> a(b > c ? b : c);", "std::string a(count, ' ');",
                       "auto a = std::string(count, ' ');", "a.assign(count, 0);",
                       "a.assign(kWindowBytes + count, 0);", "a.append(count, ' ');"),
    "pointer": ("u8* a = b;", "std::span<u8>* a = b;", "void a(const Row*);", "u8 Row::* a = b;",
                "bool (*check)(u32);", "a->b = 1;", "auto a = new Row;", "delete a;",
                "a = nullptr;", "std::unique_ptr<Row> a;", "std::shared_ptr<Row> a;",
                "use(std::addressof(a));", "use(&a);", "use(a, &b);", "auto a = &b;",
                "return &a;", "Row a{&b};", "a = c ? &a : &b;"),
    "shared state": ("static u32 count = 0;", "static u32 count;", "static usize hits(0);",
                     "static std::array<u8, 4> a{};", "static std::span<const u8> a;",
                     "static u32 count = next(1);", "thread_local u32 a = 0;", "std::thread a;",
                     "std::jthread a;"),
    "unlisted member": ("a.contains(b);", "a.starts_with(b);", "a.reset();", "a.swap(b);",
                        "a.what();", "a\n    .length();", "a.visit<u8>(b);"),
    "outside function": ("Sha256 a;",),
}
NEAR_MISSES = {
    "subscript": ("auto [a, b] = pair;", "const auto& [a, b] = pair;", "auto a = [] {};",
                  "auto a = [count](u8 b) {};", "[[nodiscard]] bool a();"),
    "suppression": ('#include "engine/io/checked/CheckedLibrary.h" // IWYU pragma: keep',),
    "include": ("#include <vector>", "#include <string_view> // IWYU pragma: keep",
                '#include "engine/core/Types.h"', '#include "engine/io/checked/SampleBuilder.h"',
                "/*\n#include <map>\n*/", "u32 include = 0;"),
    "raw access": ("std::copy(b.begin(), b.end(), std::back_inserter(a));",
                   "std::copy(b.begin(),\n          b.end(),\n          std::back_inserter(a));",
                   "a.append(metadata(b));", "u32 data = 0;", "a = strength;"),
    "cast or untyped value": ("a = static_cast<u8>(b);", "a = std::bit_cast<u32>(b);",
                              "u32 unionOfKinds = 0;", "std::optional<u8> anyKind;"),
    "unchecked member": ("a = b.at(0);", "a = b.slice(1, 2);", "a = pair.first;",
                         "a = firstKind(b);", "a.push_back(b);"),
    "iterator": ("a.insert(a.end(), b.begin(), b.end());",
                 "a.insert(a.end(), a.text.begin(), a.text.end());",
                 "m_a.insert(\n    m_a.end(), b.text.begin(), b.text.end());", "a.append(b);",
                 "extend(a);", "a = nextKind(b);"),
    "search": ("a = findings;", "a = findKind(b);", "bool mismatch = a != b;", "research(a);"),
    "library parsing": ("isDigit(a);", "a.has_value();", "m_value(value);", "a = *b;",
                        "a = getKind<u8>(b);"),
    "throw": ("throw CheckedAccessError(AccessFault::Range);", "u32 throwCount = 0;"),
    "assertion": ("static_assert(sizeof(u8) == 1);",),
    "body in a header": ("Row() = default;", "Row(const Row&) = delete;", "u32 forCount = 0;",
                         "u32 returned = 0;"),
    "unwindowed read": ("read(a);", "readKind(a);", "u32 fileRead = 0;"),
    "unbounded size": ("a.assign(kWindowBytes, 0);", "a.assign(Limits::kWindowBytes, 0);",
                       "a.assign(b);", "a.append(b);", "a.append(joined(b, c));",
                       "std::vector<u8> a;", "std::vector<u8> a{1, 2};", "std::vector<u8> a = b;",
                       "std::vector<u8> a(std::move(b));", "std::string a(b);",
                       "auto a = std::string(b);", "std::vector<u8> build(usize count, u8 a);",
                       "std::vector<u8> build(const Row& a);",
                       "std::vector<u8> build(std::vector<u8>&& a);", "std::vector<u8> build();",
                       "std::string_view a(b);",
                       "std::vector<u8> Row::build(usize count) {}"),
    "pointer": ("const Row& a = b;", "a = b * c;", "a = b && c;", "a = b & c;",
                "auto a = [&] {};", "auto a = [count, &b](u8 c) {};", "void a(Row&& b);",
                "a = *b;", "use(*b);", "return *this;", "Row(const Row&) = delete;",
                "a = newest;"),
    "shared state": ("static constexpr usize kCapacity = 16;", "static const u32 kA = 1;",
                     "constexpr static std::array<u8, 2> kA{};", "static u32 count(Row row);",
                     "static Row make();", "a = static_cast<u8>(b);"),
    "unlisted member": ("a.size();", "a.empty();", "a.at(0);", "a.emplace_back(b);", "a.clear();",
                        "a = b.fault();", "a = b.contents;", "a = 1.5;"),
    "outside function": ("Sha256Adapter a;",),
}


def file_for(rule: str) -> str:
    return READER + (".h" if rule == "body in a header" else ".cpp")


class HardenedSourceTests(unittest.TestCase):
    def rules_broken_by(self, text: str, path: str = READER + ".cpp") -> set[str]:
        return {rule for _, rule in broken_rules(path, text, DECLARED)}

    def test_the_hardened_folders_keep_every_rule(self):
        self.assertEqual(source_findings(ROOT), [])

    def test_a_folder_without_sources_does_not_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertEqual(source_findings(pathlib.Path(directory)),
                             [f"{folder} holds no source" for folder in HARDENED_FOLDERS])

    def test_each_rule_refuses_its_breaches(self):
        self.assertEqual(set(BREACHES), RULES)
        for rule, texts in BREACHES.items():
            for text in texts:
                with self.subTest(rule=rule, text=text):
                    self.assertIn(rule, self.rules_broken_by(text, file_for(rule)))

    def test_each_rule_lets_its_near_misses_pass(self):
        self.assertEqual(set(NEAR_MISSES), RULES)
        for rule, texts in NEAR_MISSES.items():
            for text in texts:
                with self.subTest(rule=rule, text=text):
                    self.assertEqual(self.rules_broken_by(text, file_for(rule)), set())

    def test_a_body_is_refused_only_in_a_header(self):
        for text in BREACHES["body in a header"]:
            with self.subTest(text=text):
                self.assertEqual(self.rules_broken_by(text), set())

    def test_words_in_texts_and_comments_are_no_code(self):
        for text in ('a = "goto b[0]->c";', 'a = R"(" goto b[0]; ")";',
                     'a = R"x(\n)" goto b[0]; ")x";', "// goto b[0]",
                     "/* goto\n b[0] */", "a = '\"'; b = '\\''; c = \"goto\";",
                     'a = "\\"goto";'):
            with self.subTest(text=text):
                self.assertEqual(self.rules_broken_by(text), set())

    def test_code_after_a_text_is_still_read(self):
        for text in ("a = 65'536; goto b; c = 1'000;", "a = '\"'; goto b;", 'a = "//"; goto b;',
                     'a = R"(")"; goto b;', "a = u8'x'; goto b;", 'a = "\\\\"; goto b;'):
            with self.subTest(text=text):
                self.assertEqual(self.rules_broken_by(text), {"cast or untyped value"})

    def test_a_finding_names_its_file_and_line(self):
        folder = next(iter(HARDENED_FOLDERS))
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            (root / folder).mkdir(parents=True)
            (root / folder / "Row.h").write_text("u8 kind(usize a) const;\n", encoding="utf-8")
            (root / folder / "Row.cpp").write_text(
                "/* a\n   b */\nu8 a = b.kind(\n    c.width(1));\n", encoding="utf-8")
            with mock.patch.dict(HARDENED_FOLDERS, {folder: HARDENED_FOLDERS[folder]}, clear=True):
                self.assertEqual(source_findings(root),
                                 [f"{folder}/Row.cpp:4: unlisted member"])

    def test_an_outside_function_is_reached_from_its_one_file(self):
        for header, (holder, members) in OUTSIDE_HEADERS.items():
            owner = pathlib.PurePosixPath(header).stem
            source = holder.replace(".h", ".cpp")
            include = f'#include "{header}"'
            calls = "".join(f"m_outside.{member}(a);" for member in sorted(members))
            with self.subTest(header=header):
                self.assertTrue((ROOT / holder).is_file())
                self.assertEqual(self.rules_broken_by(f"{include}\n{owner} m_outside;", holder),
                                 set())
                self.assertEqual(self.rules_broken_by(calls, source), set())
                self.assertEqual(self.rules_broken_by(include, source), {"include"})
                self.assertEqual(self.rules_broken_by(calls), {"unlisted member"})
                self.assertEqual(self.rules_broken_by("m_outside.hex();", source),
                                 {"unlisted member"})
                self.assertEqual(self.rules_broken_by(f"a = {owner}::hex(b);", source),
                                 {"outside function"})

    def test_only_the_buffer_factory_sizes_a_buffer(self):
        for text in BREACHES["unbounded size"]:
            with self.subTest(text=text):
                self.assertEqual(self.rules_broken_by(text, BUFFER_FACTORY), set())


class CheckedViewTests(unittest.TestCase):
    def test_the_view_compares_in_one_place(self):
        self.assertEqual(view_findings((ROOT / CHECKED_VIEW).read_text(encoding="utf-8")), [])

    def test_a_way_around_the_comparison_is_found(self):
        text = (ROOT / CHECKED_VIEW).read_text(encoding="utf-8")
        comparison = "count > m_bytes.size() || offset > m_bytes.size() - count"
        for before, after, finding in (
                (comparison, "offset + count > m_bytes.size()", "range does not compare first"),
                ("        throw CheckedAccessError(AccessFault::Range);\n", "",
                 "range does not compare first"),
                ("return CheckedBytesProxy(range(offset, count));",
                 "return CheckedBytesProxy(range(0, size()).subspan(offset, count));",
                 "subspan stands more than once"),
                ("digest.update(range(offset, count));", "digest.update(m_bytes);",
                 "the bytes are named outside the comparison"),
                ("digest.update(range(offset, count));", "digest.update({});",
                 "feed asks for no comparison"),
                ("for (const u8 byte : range(offset, count)) {\n        value |=",
                 "for (const u8 byte : littleEndianAt(offset, count)) {\n        value |=",
                 "littleEndianAt asks for no comparison"),
                ("CheckedBytesProxy::range(", "CheckedBytesProxy::part(", "range is missing"),
        ):
            with self.subTest(after=after):
                self.assertIn(before, text)
                self.assertIn(finding, view_findings(text.replace(before, after)))

    def test_only_hardened_files_and_tests_read_through_the_view(self):
        self.assertTrue((ROOT / CHECKED_VIEW).is_file())
        self.assertEqual(view_users_outside(ROOT), [])

    def test_a_reader_outside_the_hardened_folders_is_found(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            for name in (CHECKED_VIEW, "src/game/addons/Reader.cpp", "tools/Reader.h",
                         "src/engine/io/checked/deeper/Reader.cpp",
                         "tests/engine/io/checked/CheckedBytesProxyTests.cpp"):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text('#include "engine/io/checked/CheckedBytesProxy.h"\n',
                                         encoding="utf-8")
            (root / "src/game/addons/Verb.cpp").write_text(
                '#include "engine/io/UncheckedBytesProxy.h"\n', encoding="utf-8")
            self.assertEqual(sorted(view_users_outside(root)),
                             ["src/engine/io/checked/deeper/Reader.cpp",
                              "src/game/addons/Reader.cpp", "tools/Reader.h"])


class LintProfileTests(unittest.TestCase):
    def findings_for(self, *profiles: str) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            for number, profile in enumerate(profiles):
                (root / f"folder{number}").mkdir()
                (root / f"folder{number}" / ".clang-tidy").write_text(profile, encoding="utf-8")
            return lint_profile_findings(
                root, [f"folder{number}" for number in range(len(profiles))])

    def profile(self) -> str:
        return (ROOT / next(iter(HARDENED_FOLDERS)) / ".clang-tidy").read_text(encoding="utf-8")

    def test_every_hardened_folder_has_the_same_strict_profile(self):
        self.assertEqual(lint_profile_findings(ROOT, HARDENED_FOLDERS), [])

    def test_a_weaker_profile_is_found(self):
        profile = self.profile()
        self.assertEqual(self.findings_for(profile, profile), [])
        self.assertEqual(self.findings_for(profile, profile + "\n"), ["the lint profiles differ"])
        self.assertEqual(self.findings_for(profile.replace("true", "false")),
                         ["folder0 drops the project's profile"])
        self.assertEqual(self.findings_for(profile + "ExtraArgs: ['-w']\n"),
                         ["folder0 cannot be cached"])
        self.assertEqual(self.findings_for(profile.replace("Checks: >\n",
                                                           "Checks: >\n  -bugprone-*,\n")),
                         ["folder0 switches a check off"])
        checks, separator, errors = profile.partition("WarningsAsErrors")
        for name in SWITCHED_ON_CHECKS:
            with self.subTest(switched_on=name):
                self.assertEqual(self.findings_for(checks.replace(name, "") + separator + errors),
                                 [f"folder0 does not name {name}"])
        for name in ERROR_CHECKS:
            with self.subTest(error=name):
                self.assertEqual(self.findings_for(checks + separator + errors.replace(name, "")),
                                 [f"folder0 does not name {name}"])

    def test_a_folder_without_a_profile_is_found(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertEqual(lint_profile_findings(pathlib.Path(directory), ["folder"]),
                             ["folder has no lint profile"])


if __name__ == "__main__":
    unittest.main()
