import collections
import copy
import json
import pathlib
import re
import unittest
import urllib.parse

REPORTS = pathlib.Path(__file__).resolve().parent / "data" / "addons" / "verb-reports.json"
CASES = json.loads(REPORTS.read_text(encoding="utf-8"))["cases"]
REPORTED_CASES = [case for case in CASES if "report" in case]

REQUIRED = {"name", "group", "input", "arguments", "exit", "lines"}
OPTIONAL = {"continues", "report"}
CASE_COUNTS = {
    ("file", "--addon-check"): 88,
    ("folder", "--addon-check"): 13,
    ("pack", "--addon-pack"): 3,
    ("run", "--addon-run"): 2,
    ("store", "--addon-list"): 2,
    ("usage", "--addon-check"): 4,
    ("usage", "--addon-disable"): 1,
    ("usage", "--addon-enable"): 1,
    ("usage", "--addon-export"): 1,
    ("usage", "--addon-install"): 1,
    ("usage", "--addon-list"): 1,
    ("usage", "--addon-order"): 1,
    ("usage", "--addon-pack"): 1,
    ("usage", "--addon-remove"): 1,
    ("usage", "--addon-run"): 1,
    ("usage", "--addon-set"): 1,
}
AUTHORING_VERBS = ("--addon-check", "--addon-pack", "--addon-run")
STORE_VERBS = ("--addon-install", "--addon-remove", "--addon-enable", "--addon-disable",
               "--addon-export", "--addon-list", "--addon-set", "--addon-order")
VERBS = AUTHORING_VERBS + STORE_VERBS
STORE_OPTION = "--addon-store"
VERBS_THAT_TAKE_A_STORE = STORE_VERBS + ("--addon-check",)
CHANGING_VERBS = ("--addon-install", "--addon-remove", "--addon-enable", "--addon-disable",
                  "--addon-set", "--addon-order")
JUDGED_ARGUMENTS = {
    "--addon-check": 1,
    "--addon-export": 2,
    "--addon-install": 1,
    "--addon-pack": 1,
    "--addon-run": 1,
}
RESULT_EXITS = {"accepted": 0, "done": 0, "refused": 1, "usage": 2, "failed": 3}
RESULT_SUMMARIES = {
    "accepted": "check.accepted",
    "done": "store.done",
    "refused": "check.refused",
    "usage": "check.usage",
    "failed": "check.failed",
}
SUMMARY_EXITS = {RESULT_SUMMARIES[result]: code for result, code in RESULT_EXITS.items()}
REPORT_REQUIRED = {"report", "verb", "game", "result", "findings"}
REPORT_OPTIONAL = {"refusal", "path", "data"}
FINDING_REQUIRED = {"path", "line", "column", "severity", "code", "values"}
ACCEPTED_DATA_REQUIRED = {"package", "addon", "title", "version", "class", "kinds", "bytes",
                          "scripts", "save"}
ACCEPTED_DATA_OPTIONAL = {"author", "summary", "license", "standing", "other"}
SECONDS_IN_A_DAY = 86400
MOST_ENTRIES = 256
MOST_FINDINGS_OF_AN_ENTRY = 8
PACKAGE_ID = r"[0-9a-f]{64}"
ADDON_ID = r"[a-z0-9-]{3,32}"
VERSION = r"[0-9]+\.[0-9]+\.[0-9]+"
STORE_STATES = ("none", "sound", "damaged", "newer", "unreadable", "not-local")
ORIGINS = {"installed": "file", "received": "room"}


def is_text(limit: int):
    return lambda value: isinstance(value, str) and 0 < len(value) <= limit


def is_one_of(*words):
    return lambda value: isinstance(value, str) and value in words


def is_matching(pattern: str):
    return lambda value: isinstance(value, str) and re.fullmatch(pattern, value) is not None


def is_flag(value) -> bool:
    return isinstance(value, bool)


def is_count(value) -> bool:
    return type(value) is int and value >= 0


def is_day(value) -> bool:
    return is_count(value) and value % SECONDS_IN_A_DAY == 0


def is_list_of(check, lowest: int, highest: int):
    return lambda value: (isinstance(value, list) and lowest <= len(value) <= highest
                          and all(check(item) for item in value))


def is_finding_of_an_entry(value) -> bool:
    return (isinstance(value, dict) and value.keys() == FINDING_REQUIRED
            and [value["path"], value["line"], value["column"]] == ["-", 0, 0]
            and value["severity"] in SEVERITIES
            and is_matching(CODE)(value["code"]) and isinstance(value["values"], dict))


CHANGED = {"package": is_matching(PACKAGE_ID), "changed": is_flag}
SWITCHED_OFF = {"disabled": is_matching(PACKAGE_ID)}
EXPORTED = {"package": is_matching(PACKAGE_ID), "bytes": is_count}
LISTING = {"store": lambda value: isinstance(value, dict),
           "entries": is_list_of(lambda entry: isinstance(entry, dict), 0, MOST_ENTRIES)}
STORE_FACTS = {
    "state": is_one_of(*STORE_STATES),
    "writable": is_flag,
    "lock": is_one_of("free", "held"),
    "bytes": is_count,
    "untaken": is_count,
}
ENTRY = {
    "package": is_matching(PACKAGE_ID),
    "addon": is_matching(ADDON_ID),
    "title": is_text(48),
    "version": is_matching(VERSION),
    "class": is_one_of("local", "shared"),
    "kinds": is_list_of(is_text(32), 0, 64),
    "bytes": is_count,
    "file": is_text(54),
    "origin": is_one_of("file", "room"),
    "state": is_one_of("installed", "received"),
    "enabled": is_flag,
    "scripts": lambda value: value is False,
    "save": is_one_of("none", "play", "more"),
    "receivedAt": is_day,
    "usedAt": is_day,
}
ROOTED_PATH = r"\{root\}/(?:[!-$&-\[\]-~]|%[0-9A-F]{2})+"
ESCAPED_PATH = rf"\A{ROOTED_PATH}\Z"
PART = r"[a-z0-9_./-]+"
SEVERITIES = ("error", "warning", "note")
CODE = r"[a-z]+\.[a-z-]+"
LINE = (rf"\A(?:-:0:0|{ROOTED_PATH}(?:!{PART})?:[0-9]+:[0-9]+) (?:{'|'.join(SEVERITIES)}) {CODE}"
        r"(?: [a-z]+=[!-~]+)*\Z")
UNESCAPED = "".join(map(chr, range(0x21, 0x7F))).replace("%", "")
UNWRITABLE_REPORT = "check-report-not-writable"
LONGEST_REPORTS = ["folder-with-130-errors"]
ENTRY_OPTIONAL = {
    "author": is_text(48),
    "summary": is_text(160),
    "license": is_text(32),
    "lastRun": is_text(64),
    "findings": is_list_of(is_finding_of_an_entry, 1, MOST_FINDINGS_OF_AN_ENTRY),
    "conflicts": is_list_of(is_matching(PACKAGE_ID), 1, MOST_FINDINGS_OF_AN_ENTRY),
}
PACKAGE_SAMPLE = "a107acd483bcb190" + "0" * 48
OTHER_PACKAGE_SAMPLE = "8276b6fb3ffed265" + "0" * 48
CLASH_SAMPLE = {"path": "-", "line": 0, "column": 0, "severity": "error",
                "code": "definition.clash", "values": {"first": PACKAGE_SAMPLE}}
ENTRY_SAMPLE = {
    "package": PACKAGE_SAMPLE, "addon": "evening-walk", "title": "Evening Walk",
    "version": "1.0.0", "class": "shared", "kinds": ["stage-list"], "bytes": 609,
    "file": "evening-walk-a107acd483bcb190.gwad", "origin": "file", "state": "installed",
    "enabled": True, "scripts": False, "save": "play", "receivedAt": 1798416000,
    "usedAt": 1798416000,
}
LISTING_SAMPLE = {
    "store": {"state": "sound", "writable": True, "lock": "free", "bytes": 609, "untaken": 0},
    "entries": [ENTRY_SAMPLE],
}


def shape_faults(where: str, value: dict, required: dict, optional: dict) -> list:
    known = {**required, **optional}
    return ([f"{where} lacks {member}" for member in required if member not in value]
            + [f"{where} has {member}" for member in value if member not in known]
            + [f"{where}.{member}" for member, check in known.items()
               if member in value and not check(value[member])])


def entry_faults(entry: dict) -> list:
    faults = shape_faults("entry", entry, ENTRY, ENTRY_OPTIONAL)
    if faults:
        return faults
    if entry["file"] != f"{entry['addon']}-{entry['package'][:16]}.gwad":
        faults.append("entry.file is not named after the package")
    if entry["origin"] != ORIGINS[entry["state"]]:
        faults.append("entry.origin does not agree with the state")
    return faults


def listing_faults(data: dict) -> list:
    faults = shape_faults("data", data, LISTING, {})
    if faults:
        return faults
    faults = shape_faults("store", data["store"], STORE_FACTS, {})
    faults += [fault for entry in data["entries"] for fault in entry_faults(entry)]
    if not faults and data["store"]["bytes"] != sum(entry["bytes"] for entry in data["entries"]):
        faults.append("store.bytes is not the sum of the entries")
    return faults


def done_data_faults(verb: str, data: dict) -> list:
    if verb == "--addon-list":
        return listing_faults(data)
    if verb == "--addon-export":
        return shape_faults("data", data, EXPORTED, {})
    if verb in CHANGING_VERBS:
        return shape_faults("data", data, CHANGED, SWITCHED_OFF if verb == "--addon-enable" else {})
    return [f"{verb} is never done"]


def store_option_faults(words: list) -> list:
    named = [word for option, word in zip(words, words[1:]) if option == STORE_OPTION]
    faults = [f"{word} is outside the root" for word in named if not word.startswith("{root}/")]
    if len(named) > 1:
        faults.append("a store is named twice")
    if named and words[0] not in VERBS_THAT_TAKE_A_STORE:
        faults.append(f"{words[0]} takes no store")
    return faults


def with_member(sample: dict, *places, value) -> dict:
    changed = copy.deepcopy(sample)
    target = changed
    for place in places[:-1]:
        target = target[place]
    target[places[-1]] = value
    return changed


def without_member(sample: dict, *places) -> dict:
    changed = copy.deepcopy(sample)
    target = changed
    for place in places[:-1]:
        target = target[place]
    del target[places[-1]]
    return changed


def line_of(finding: dict) -> str:
    part = f"!{finding['part']}" if "part" in finding else ""
    values = "".join(f" {key}={value}" for key, value in finding["values"].items())
    return (f"{finding['path']}{part}:{finding['line']}:{finding['column']} "
            f"{finding['severity']} {finding['code']}{values}")


def code_of(line: str) -> str:
    return line.split(" ")[2]


def verb_of(case: dict) -> str:
    return case["arguments"][0]


def judged_path_of(case: dict) -> str:
    argument = JUDGED_ARGUMENTS.get(verb_of(case))
    if argument is None or case["group"] == "usage":
        return "-"
    return urllib.parse.quote(case["arguments"][argument], safe=UNESCAPED)


def summary_path_of(case: dict) -> str:
    is_done = code_of(case["lines"][-1]) == RESULT_SUMMARIES["done"]
    return "-" if is_done else judged_path_of(case)


def error_codes(report: dict) -> list:
    return [finding["code"] for finding in report["findings"] if finding["severity"] == "error"]


class AddonVerbReportTests(unittest.TestCase):
    def test_the_file_is_ascii_with_one_case_on_each_line(self):
        content = REPORTS.read_bytes()
        self.assertTrue(content.isascii())
        self.assertNotIn(b"\r", content)
        self.assertTrue(content.endswith(b"\n"))
        lines = content.decode("ascii").splitlines()
        self.assertEqual(lines[:2] + lines[-1:], ['{"format":1,', '"cases":[', "]}"])
        self.assertEqual(len(lines), len(CASES) + 3)
        self.assertEqual([json.loads(line.rstrip(",")) for line in lines[2:-1]], CASES)

    def test_the_cases_stand_in_the_order_of_their_names(self):
        names = [case["name"] for case in CASES]
        self.assertEqual(names, sorted(set(names)))

    def test_every_case_has_the_known_members_and_a_well_formed_name(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                self.assertEqual(case.keys() - OPTIONAL, REQUIRED)
                self.assertRegex(case["name"], r"\A[a-z0-9-]+\Z")
                self.assertRegex(case["input"], r"\A[a-z0-9-]+\Z")
                self.assertIn(case["exit"], range(4))
                self.assertEqual({type(word) for word in case["arguments"]}, {str})
                self.assertEqual({type(line) for line in case["lines"]}, {str})

    def test_each_verb_has_its_number_of_cases_in_each_group(self):
        self.assertEqual(collections.Counter((case["group"], verb_of(case)) for case in CASES),
                         CASE_COUNTS)

    def test_the_lines_are_the_findings_written_out(self):
        for case in REPORTED_CASES:
            with self.subTest(case=case["name"]):
                self.assertEqual(case["lines"],
                                 [line_of(finding) for finding in case["report"]["findings"]])

    def test_every_line_has_the_form_of_a_finding(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                for line in case["lines"]:
                    self.assertRegex(line, LINE)
                if "report" not in case:
                    self.assertEqual(len(case["lines"]), 1)

    def test_the_last_line_is_the_summary(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                codes = [code_of(line) for line in case["lines"]]
                self.assertEqual([place for place, code in enumerate(codes)
                                  if code in SUMMARY_EXITS], [len(codes) - 1])
                self.assertEqual(case["lines"][-1].split(" ")[:2],
                                 [f"{summary_path_of(case)}:0:0", "note"])

    def test_the_result_agrees_with_the_exit_code(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                summary = code_of(case["lines"][-1])
                self.assertEqual(case["exit"], SUMMARY_EXITS[summary])
                result = case.get("report", {}).get("result")
                if "report" in case:
                    self.assertEqual(case["exit"], RESULT_EXITS[result])
                    self.assertEqual(summary, RESULT_SUMMARIES[result])
                goes_on = result == "accepted" and verb_of(case) == "--addon-run"
                self.assertIs(case.get("continues"), True if goes_on else None)

    def test_the_refusal_is_the_first_error(self):
        for case in REPORTED_CASES:
            with self.subTest(case=case["name"]):
                report = case["report"]
                self.assertEqual("refusal" in report, report["result"] == "refused")
                if "refusal" in report:
                    self.assertEqual(report["refusal"], error_codes(report)[0])

    def test_the_envelope_has_its_members(self):
        for case in REPORTED_CASES:
            with self.subTest(case=case["name"]):
                report = case["report"]
                self.assertEqual(report.keys() - REPORT_OPTIONAL, REPORT_REQUIRED)
                self.assertEqual(report["report"], 1)
                self.assertEqual(report["verb"], verb_of(case)[2:])
                self.assertEqual(report["game"], "1.2.0-beta")
                has_path = verb_of(case) in JUDGED_ARGUMENTS and report["result"] != "usage"
                self.assertEqual(report.get("path"), judged_path_of(case) if has_path else None)
                self.assertEqual("data" in report, report["result"] in ("accepted", "done"))
                self.assertNotIn(": null", json.dumps(report))

    def test_the_data_of_an_accepted_package_agrees_with_its_summary(self):
        for case in REPORTED_CASES:
            if case["report"]["result"] != "accepted":
                continue
            with self.subTest(case=case["name"]):
                data = case["report"]["data"]
                values = case["report"]["findings"][-1]["values"]
                self.assertEqual(data.keys() - ACCEPTED_DATA_OPTIONAL, ACCEPTED_DATA_REQUIRED)
                self.assertEqual(
                    [data["package"], data["class"], ",".join(data["kinds"]), data["save"],
                     data["bytes"]],
                    [values[key] for key in ("id", "class", "kinds", "save", "size")])

    def test_the_data_of_a_store_verb_has_the_shape_of_its_verb(self):
        for case in REPORTED_CASES:
            if case["report"]["result"] == "done":
                with self.subTest(case=case["name"]):
                    self.assertEqual(done_data_faults(verb_of(case), case["report"]["data"]), [])

    def test_the_shapes_of_what_a_store_verb_did(self):
        changed = {"package": PACKAGE_SAMPLE, "changed": True}
        switched = {**changed, "disabled": OTHER_PACKAGE_SAMPLE}
        exported = {"package": PACKAGE_SAMPLE, "bytes": 609}
        for verb in CHANGING_VERBS:
            self.assertEqual(done_data_faults(verb, changed), [])
        self.assertEqual(done_data_faults("--addon-enable", switched), [])
        self.assertEqual(done_data_faults("--addon-install", switched), ["data has disabled"])
        self.assertEqual(done_data_faults("--addon-remove", {"package": "a107", "changed": 1}),
                         ["data.package", "data.changed"])
        self.assertEqual(done_data_faults("--addon-export", exported), [])
        self.assertEqual(done_data_faults("--addon-export", changed),
                         ["data lacks bytes", "data has changed"])
        self.assertEqual(done_data_faults("--addon-check", changed),
                         ["--addon-check is never done"])

    def test_the_shape_of_a_listing(self):
        first = ("entries", 0)
        full_entry = {**ENTRY_SAMPLE, "author": "Sample Author", "summary": "A few walkers.",
                      "license": "CC0-1.0", "lastRun": "package.corrupt",
                      "findings": [CLASH_SAMPLE], "conflicts": [OTHER_PACKAGE_SAMPLE]}
        for sound in (LISTING_SAMPLE, with_member(LISTING_SAMPLE, *first, value=full_entry)):
            self.assertEqual(done_data_faults("--addon-list", sound), [])
        for places, value, fault in (
                (("store", "state"), "fine", "store.state"),
                (("store", "lock"), "busy", "store.lock"),
                (("store", "writable"), 1, "store.writable"),
                (("store", "untaken"), -1, "store.untaken"),
                (("store", "policy"), "", "store has policy"),
                (("store", "bytes"), 610, "store.bytes is not the sum of the entries"),
                (("entries",), [ENTRY_SAMPLE] * 257, "data.entries"),
                (first + ("addon",), "Evening", "entry.addon"),
                (first + ("title",), "a" * 49, "entry.title"),
                (first + ("version",), "1.0", "entry.version"),
                (first + ("scripts",), True, "entry.scripts"),
                (first + ("receivedAt",), 1798416001, "entry.receivedAt"),
                (first + ("lastRun",), "", "entry.lastRun"),
                (first + ("conflicts",), [], "entry.conflicts"),
                (first + ("conflicts",), [PACKAGE_SAMPLE] * 9, "entry.conflicts"),
                (first + ("findings",), [{"code": "package.corrupt"}], "entry.findings"),
                (first + ("origin",), "room", "entry.origin does not agree with the state"),
                (first + ("file",), "walk.gwad", "entry.file is not named after the package")):
            with self.subTest(places=places):
                self.assertEqual(done_data_faults(
                    "--addon-list", with_member(LISTING_SAMPLE, *places, value=value)), [fault])
        for places, fault in ((("store",), "data lacks store"),
                              (("store", "lock"), "store lacks lock"),
                              (first + ("save",), "entry lacks save")):
            with self.subTest(places=places):
                self.assertEqual(done_data_faults(
                    "--addon-list", without_member(LISTING_SAMPLE, *places)), [fault])

    def test_the_path_of_a_summary_is_what_the_verb_judges_unless_it_is_done(self):
        for words, summary, path in (
                (["--addon-install", "{root}/a walk.gwad"], "check.refused",
                 "{root}/a%20walk.gwad"),
                (["--addon-export", PACKAGE_SAMPLE, "{root}/copy.gwad"], "check.failed",
                 "{root}/copy.gwad"),
                (["--addon-install", "{root}/walk.gwad"], "store.done", "-"),
                (["--addon-enable", PACKAGE_SAMPLE], "check.refused", "-"),
                (["--addon-check", "{root}/walk.gwad"], "check.accepted", "{root}/walk.gwad")):
            with self.subTest(words=words):
                self.assertEqual(summary_path_of({"group": "store", "arguments": words,
                                                  "lines": [f"-:0:0 note {summary}"]}), path)

    def test_a_finding_has_its_members(self):
        for case in REPORTED_CASES:
            for finding in case["report"]["findings"]:
                with self.subTest(case=case["name"], finding=finding):
                    self.assertEqual(finding.keys() - {"part"}, FINDING_REQUIRED)
                    if finding["path"] != "-":
                        self.assertRegex(finding["path"], ESCAPED_PATH)
                    if "part" in finding:
                        self.assertRegex(finding["part"], rf"\A{PART}\Z")
                    self.assertEqual([type(finding[member]) for member in ("line", "column")],
                                     [int, int])
                    self.assertIn(finding["severity"], SEVERITIES)
                    self.assertRegex(finding["code"], rf"\A{CODE}\Z")
                    self.assertIs(type(finding["values"]), dict)
                    for value in finding["values"].values():
                        self.assertIn(type(value), (int, float, str))
                    self.assertGreater(finding["values"].get("os", 1), 0)

    def test_no_report_has_more_than_a_hundred_and_two_findings(self):
        longest = []
        for case in REPORTED_CASES:
            with self.subTest(case=case["name"]):
                report = case["report"]
                *found, summary = report["findings"]
                self.assertLessEqual(len(report["findings"]), 102)
                truncated = [place for place, finding in enumerate(found)
                             if finding["code"] == "check.truncated"]
                self.assertEqual(truncated, [100] if len(found) > 100 else [])
                if truncated:
                    longest.append(case["name"])
                if summary["code"] == "check.refused":
                    errors, listed = summary["values"]["errors"], len(error_codes(report))
                    self.assertGreaterEqual(errors, listed)
                    if not truncated:
                        self.assertEqual(errors, listed)
        self.assertEqual(longest, LONGEST_REPORTS)

    def test_every_command_line_names_a_verb(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                words = case["arguments"]
                self.assertIn(words[0], VERBS)
                self.assertEqual(("--report", "{report}") in zip(words, words[1:]),
                                 "report" in case or case["name"] == UNWRITABLE_REPORT)
                self.assertNotIn("\\", "".join(words))

    def test_a_store_is_named_once_below_the_root_by_a_verb_that_takes_one(self):
        for case in CASES:
            if case["group"] != "usage":
                with self.subTest(case=case["name"]):
                    self.assertEqual(store_option_faults(case["arguments"]), [])
        named = ["--addon-store", "{root}/data"]
        for words, faults in (
                (["--addon-list"], []),
                (["--addon-list", *named], []),
                (["--addon-check", "{root}/walk.gwad", *named], []),
                (["--addon-pack", "{root}/walk", "{root}/walk.gwad", *named],
                 ["--addon-pack takes no store"]),
                (["--addon-list", *named, *named], ["a store is named twice"]),
                (["--addon-list", "--addon-store", "C:/games"], ["C:/games is outside the root"])):
            with self.subTest(words=words):
                self.assertEqual(store_option_faults(words), faults)


if __name__ == "__main__":
    unittest.main()
