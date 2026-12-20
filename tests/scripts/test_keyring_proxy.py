import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import keyring_proxy
from keyring_proxy import (KEYRING_SOURCE, MAX_LIST_LEN, NO_TRUSTED_KEY, KeyringProxy, SignatureRefused,
                           compiled_keys, debug_text, key_id, release_keys, rust_lines, signature_key_id)
import minisign_fixtures
from minisign_fixtures import CI_STAND_IN, OFFLINE_STAND_IN, TEST_KEY, public_line, signature, trusted_comment

VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "signature-vectors.json")
                     .read_text(encoding="utf-8"))
FIXTURE_KEYS = {"testKey": TEST_KEY, "offlineStandIn": OFFLINE_STAND_IN, "ciStandIn": CI_STAND_IN}
KEYRING_TEXT = (ROOT / KEYRING_SOURCE).read_text(encoding="utf-8")
LIST_NAME = "GauntletDarkLegacy-1.0.0-beta-windows-x64.sha256"
VERSION = "1.0.0-beta"
LISTED = b"a checksum list\n"
SPARE_STAND_IN = (b"gdl spare stand-in key, not real", b"GDL-SPAR")


def verdict(keys, listed, list_name, version, signed):
    try:
        KeyringProxy.of(keys).verify_list(listed, list_name, version, signed)
    except SignatureRefused as refusal:
        return str(refusal)
    return None


class KeyringProxyTests(unittest.TestCase):
    def test_every_shared_vector_gets_the_launchers_verdict(self):
        self.assertEqual(VECTORS["schema"], 1)
        names = [case["name"] for case in VECTORS["cases"]]
        self.assertEqual(len(names), len(set(names)))
        for case in VECTORS["cases"]:
            with self.subTest(case=case["name"]):
                self.assertIn(case["signer"], VECTORS["keys"])
                keys = [VECTORS["keys"][name] for name in case["keys"]]
                self.assertEqual(verdict(keys, case["list"].encode("utf-8"), case["listName"],
                                         case["version"], case["signature"].encode("utf-8")),
                                 case["refusal"])

    def test_the_vectors_cover_acceptance_and_every_refusal_the_ci_route_can_meet(self):
        refusals = {case["refusal"] for case in VECTORS["cases"]}
        self.assertIn(None, refusals)
        for detail in (NO_TRUSTED_KEY, keyring_proxy.MALFORMED, keyring_proxy.LEGACY_REFUSED,
                       keyring_proxy.NOT_VERIFIED, keyring_proxy.OTHER_ALGORITHM,
                       "its trusted comment gives no version"):
            self.assertIn(detail, refusals)
        accepted = [case for case in VECTORS["cases"] if case["signer"] == "ciRouteTestKey"
                    and case["refusal"] is None]
        self.assertTrue(any("\r\n" in case["signature"] for case in accepted))
        self.assertTrue(any("\r\n" not in case["signature"] for case in accepted))

    def test_the_fixture_made_vectors_are_what_the_fixtures_sign(self):
        made = [case for case in VECTORS["cases"] if case["signer"] in FIXTURE_KEYS and not case["edited"]]
        self.assertGreater(len(made), 5)
        for case in made:
            with self.subTest(case=case["name"]):
                text = case["signature"]
                line_end = "\r\n" if "\r\n" in text else "\n"
                comment = rust_lines(text)[2][len(keyring_proxy.TRUSTED_PREFIX):]
                self.assertEqual(signature(FIXTURE_KEYS[case["signer"]], case["list"].encode("utf-8"), comment,
                                           line_end=line_end), text)

    def test_the_fixtures_sign_as_the_launchers_own_test_signer_pins(self):
        pinned = next(case for case in VECTORS["cases"] if case["name"] == "testKeyAccepted")
        self.assertEqual(pinned["list"].encode("utf-8"), LISTED)
        self.assertIn("RURHREwtVEVTVAEj/PQqBR4Er7TG8QEWycjQwJIMogM/1LcF7zVxjPeDugAHfgvJqeZYDclYB+1RncTt",
                      pinned["signature"])

    def test_the_test_seed_gives_the_keyrings_test_public_key(self):
        self.assertEqual(keyring_proxy.TEST_PUBLIC_KEY.findall(KEYRING_TEXT), [public_line(TEST_KEY)])
        self.assertEqual(VECTORS["keys"]["testKey"], public_line(TEST_KEY))

    def test_the_compiled_keyring_holds_two_distinct_release_keys_none_a_tests_key(self):
        keys = compiled_keys(ROOT)
        self.assertEqual(keys._fields, ("offline", "ci"))
        self.assertEqual(release_keys(KEYRING_TEXT), tuple(keys))
        self.assertNotEqual(key_id(keys.offline), key_id(keys.ci))
        KeyringProxy.of(keys)
        for name, line in VECTORS["keys"].items():
            with self.subTest(key=name):
                self.assertNotIn(line, keys)
                self.assertNotIn(key_id(line), {key_id(release) for release in keys})
        self.assertNotIn(public_line(TEST_KEY), keys)
        self.assertNotEqual(VECTORS["keys"]["ciRouteTestKey"], public_line(TEST_KEY))

    def reshaped(self, block, extra=""):
        text = keyring_proxy.RELEASE_KEYS.sub(lambda _: block, KEYRING_TEXT, count=1) + extra
        return release_keys(text)

    def test_a_reshaped_release_keys_block_is_refused(self):
        offline, ci = public_line(OFFLINE_STAND_IN), public_line(CI_STAND_IN)
        good = f'const RELEASE_KEYS: &[&str] = &[\n    "{offline}",\n    "{ci}",\n];'
        self.assertEqual(self.reshaped(good), (offline, ci))
        ed_tagged = "RUR" + offline[3:]
        other_key_same_id = public_line((CI_STAND_IN[0], OFFLINE_STAND_IN[1]))
        for label, block, extra, message in (
                ("absent", "", "", "exactly one RELEASE_KEYS"),
                ("twice", good, "\n" + good + "\n", "exactly one RELEASE_KEYS"),
                ("a comment inside", good.replace("[\n", "[\n    // offline\n", 1), "", "exactly one"),
                ("on one line", f'const RELEASE_KEYS: &[&str] = &["{offline}", "{ci}"];', "", "exactly one"),
                ("too short", good.replace(ci, ci[:-4]), "",
                 "key 2 of RELEASE_KEYS is no minisign Ed25519 public key"),
                ("padded", good.replace(ci, ci + "="), "", "key 2 of RELEASE_KEYS is no"),
                ("prehashed tag", good.replace(offline, ed_tagged), "", "key 1 of RELEASE_KEYS is no"),
                ("same id twice", good.replace(ci, other_key_same_id), "", "has the id of a key before it"),
                ("the test key", good.replace(ci, public_line(TEST_KEY)), "", "the tests' own key")):
            with self.subTest(label=label), self.assertRaisesRegex(ValueError, message):
                self.reshaped(block, extra)

    def test_only_two_release_keys_make_the_offline_and_ci_pair(self):
        lines = [public_line(OFFLINE_STAND_IN), public_line(CI_STAND_IN), public_line(SPARE_STAND_IN)]
        with tempfile.TemporaryDirectory() as temporary:
            minisign_fixtures.write_launcher_sources(temporary, lines[:2])
            self.assertEqual(tuple(compiled_keys(temporary)), tuple(lines[:2]))
            for count in (1, 3):
                minisign_fixtures.write_launcher_sources(temporary, lines[:count])
                with self.subTest(count=count), self.assertRaisesRegex(
                        ValueError, f"holds {count} release keys, not the offline key and the CI key"):
                    compiled_keys(temporary)

    def test_an_oversized_or_non_utf8_signature_is_refused_before_it_is_read(self):
        keys = [public_line(TEST_KEY)]
        good = signature(TEST_KEY, LISTED, trusted_comment(LIST_NAME, VERSION)).encode("utf-8")
        self.assertIsNone(verdict(keys, LISTED, LIST_NAME, VERSION, good))
        padded = good + b"\n" * (MAX_LIST_LEN - len(good))
        self.assertIsNone(verdict(keys, LISTED, LIST_NAME, VERSION, padded))
        self.assertEqual(verdict(keys, LISTED, LIST_NAME, VERSION, padded + b"\n"),
                         f"it holds more than {MAX_LIST_LEN} bytes")
        self.assertEqual(verdict(keys, LISTED, LIST_NAME, VERSION, good + b"\xff"), "it is not UTF-8 text")
        self.assertEqual(verdict(keys, LISTED, LIST_NAME, VERSION, b""), "its first line is not an untrusted comment")

    def test_lines_are_split_as_rust_splits_them(self):
        for text, lines in (("a\nb", ["a", "b"]), ("a\nb\n", ["a", "b"]), ("a\r\nb\r\n", ["a", "b"]),
                            ("a\nb\r", ["a", "b\r"]), ("a\rb\n", ["a\rb"]), ("a\x0bb\x0cc d", ["a\x0bb\x0cc d"]),
                            ("\n", [""]), ("", []), ("a\n\nb", ["a", "", "b"]), ("a\r\r\n", ["a\r"])):
            with self.subTest(text=text):
                self.assertEqual(rust_lines(text), lines)

    def test_key_ids_read_as_minisign_prints_them(self):
        self.assertEqual(key_id(VECTORS["keys"]["ciRouteTestKey"]), "88B3B6B7641BFFAF")
        self.assertEqual(key_id(public_line(TEST_KEY)), b"GDL-TEST"[::-1].hex().upper())
        made = signature(CI_STAND_IN, LISTED, trusted_comment(LIST_NAME, VERSION)).encode("utf-8")
        self.assertEqual(signature_key_id(made), key_id(public_line(CI_STAND_IN)))
        for broken in (b"untrusted comment: x\nnot base64\n", b"\xff", b""):
            with self.subTest(signature=broken):
                self.assertIsNone(signature_key_id(broken))

    def test_a_line_that_is_no_public_key_is_refused_by_its_place(self):
        good = public_line(TEST_KEY)
        for bad in ("", "not a key", good + "=", good[:-1], " " + good, "RVh" + good[3:]):
            with self.subTest(bad=bad), self.assertRaisesRegex(
                    SignatureRefused, "^key 2 of the keyring is no minisign public key$"):
                KeyringProxy.of([good, bad])
        KeyringProxy.of(["RUR" + good[3:]])

    def test_refusals_quote_values_as_the_launcher_prints_them(self):
        for text, shown in (("plain", '"plain"'), ('a"b\\c', '"a\\"b\\\\c"'), ("\0\r\n", '"\\0\\r\\n"'),
                            ("\x01\x7f", '"\\u{1}\\u{7f}"'), ("café", '"café"'), ("", '""')):
            with self.subTest(text=text):
                self.assertEqual(debug_text(text), shown)


if __name__ == "__main__":
    unittest.main()
