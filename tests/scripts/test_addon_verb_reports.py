import collections
import json
import pathlib
import unittest

REPORTS = pathlib.Path(__file__).resolve().parent / "data" / "addons" / "verb-reports.json"
CASES = json.loads(REPORTS.read_text(encoding="utf-8"))["cases"]
REPORTED_CASES = [case for case in CASES if "report" in case]

REQUIRED = {"name", "sample", "step", "group", "input", "arguments", "exit", "lines"}
OPTIONAL = {"continues", "report"}
GROUP_COUNTS = {
    ("M1a", "file"): 88,
    ("M1a", "usage"): 14,
    ("M1a", "folder"): 13,
    ("M1a", "pack"): 3,
    ("M1a", "run"): 2,
    ("M1b", "store"): 2,
}
AUTHORING_VERBS = ("--addon-check", "--addon-pack", "--addon-run")
STORE_VERBS = ("--addon-install", "--addon-remove", "--addon-enable", "--addon-disable",
               "--addon-export", "--addon-list", "--addon-set", "--addon-order")
VERBS = AUTHORING_VERBS + STORE_VERBS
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
ESCAPED_PATH = r"\A\{root\}/(?:[!-$&-\[\]-~]|%[0-9A-F]{2})+\Z"
UNWRITABLE_REPORT_SAMPLE = "VR-91"


def line_of(finding: dict) -> str:
    part = f"!{finding['part']}" if "part" in finding else ""
    values = "".join(f" {key}={value}" for key, value in finding["values"].items())
    return (f"{finding['path']}{part}:{finding['line']}:{finding['column']} "
            f"{finding['severity']} {finding['code']}{values}")


def code_of(line: str) -> str:
    return line.split(" ")[2]


def error_codes(report: dict) -> list:
    return [finding["code"] for finding in report["findings"] if finding["severity"] == "error"]


class AddonVerbReportTests(unittest.TestCase):
    def test_the_file_is_ascii_with_one_case_on_each_line(self):
        content = REPORTS.read_bytes()
        self.assertTrue(content.isascii())
        self.assertNotIn(b"\r", content)
        self.assertNotIn(b"<OP-", content)
        self.assertTrue(content.endswith(b"\n"))
        lines = content.decode("ascii").splitlines()
        self.assertEqual(lines[:2] + lines[-1:], ['{"format":1,', '"cases":[', "]}"])
        self.assertEqual(len(lines), len(CASES) + 3)
        self.assertEqual([json.loads(line.rstrip(",")) for line in lines[2:-1]], CASES)

    def test_every_case_has_the_known_members_and_a_name_and_sample_of_its_own(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                self.assertEqual(case.keys() - OPTIONAL, REQUIRED)
                self.assertRegex(case["name"], r"\A[a-z0-9-]+\Z")
                self.assertRegex(case["sample"], r"\AVR-[0-9]{2,3}\Z")
                self.assertRegex(case["input"], r"\A[a-z0-9-]+\Z")
                self.assertIn((case["step"], case["group"]), GROUP_COUNTS)
                self.assertIn(case["exit"], range(4))
                self.assertEqual({type(word) for word in case["arguments"]}, {str})
                self.assertEqual({type(line) for line in case["lines"]}, {str})
        for member in ("name", "sample"):
            counts = collections.Counter(case[member] for case in CASES)
            self.assertEqual([text for text, count in counts.items() if count > 1], [])

    def test_each_group_has_its_number_of_cases(self):
        self.assertEqual(collections.Counter((case["step"], case["group"]) for case in CASES),
                         GROUP_COUNTS)

    def test_the_lines_are_the_findings_written_out(self):
        for case in REPORTED_CASES:
            with self.subTest(case=case["name"]):
                self.assertEqual(case["lines"],
                                 [line_of(finding) for finding in case["report"]["findings"]])

    def test_the_last_line_is_the_summary(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                codes = [code_of(line) for line in case["lines"]]
                self.assertEqual([place for place, code in enumerate(codes)
                                  if code in SUMMARY_EXITS], [len(codes) - 1])

    def test_the_result_agrees_with_the_exit_code(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                summary = code_of(case["lines"][-1])
                self.assertEqual(case["exit"], SUMMARY_EXITS[summary])
                result = case.get("report", {}).get("result")
                if "report" in case:
                    self.assertEqual(case["exit"], RESULT_EXITS[result])
                    self.assertEqual(summary, RESULT_SUMMARIES[result])
                goes_on = result == "accepted" and case["arguments"][0] == "--addon-run"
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
                verb = next(word for word in case["arguments"] if word in VERBS)
                self.assertEqual(report.keys() - REPORT_OPTIONAL, REPORT_REQUIRED)
                self.assertEqual(report["report"], 1)
                self.assertEqual(report["verb"], verb[2:])
                self.assertEqual(report["game"], "1.2.0-beta")
                self.assertEqual("path" in report,
                                 verb in AUTHORING_VERBS and report["result"] != "usage")
                if "path" in report:
                    self.assertRegex(report["path"], ESCAPED_PATH)
                self.assertEqual("data" in report, report["result"] in ("accepted", "done"))
                if case["step"] == "M1a":
                    self.assertNotIn("standing", report.get("data", {}))

    def test_a_finding_has_its_members(self):
        for case in REPORTED_CASES:
            for finding in case["report"]["findings"]:
                with self.subTest(case=case["name"], finding=finding):
                    self.assertEqual(finding.keys() - {"part"}, FINDING_REQUIRED)
                    if finding["path"] != "-":
                        self.assertRegex(finding["path"], ESCAPED_PATH)
                    if "part" in finding:
                        self.assertRegex(finding["part"], r"\A[a-z0-9_./-]+\Z")
                    self.assertEqual([type(finding[member]) for member in ("line", "column")],
                                     [int, int])
                    self.assertIn(finding["severity"], ("error", "warning", "note"))
                    self.assertRegex(finding["code"], r"\A[a-z]+\.[a-z-]+\Z")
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
                    longest.append(case["sample"])
                if summary["code"] == "check.refused":
                    errors, listed = summary["values"]["errors"], len(error_codes(report))
                    self.assertGreaterEqual(errors, listed)
                    if not truncated:
                        self.assertEqual(errors, listed)
        self.assertEqual(longest, ["VR-185"])

    def test_every_command_line_names_a_verb(self):
        for case in CASES:
            with self.subTest(case=case["name"]):
                words = case["arguments"]
                self.assertIn(words[0], VERBS)
                self.assertEqual(("--report", "{report}") in zip(words, words[1:]),
                                 "report" in case or case["sample"] == UNWRITABLE_REPORT_SAMPLE)
                self.assertNotIn("\\", "".join(words))


if __name__ == "__main__":
    unittest.main()
