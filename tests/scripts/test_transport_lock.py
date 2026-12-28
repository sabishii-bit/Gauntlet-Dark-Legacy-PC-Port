import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOCK = ROOT / "src/engine/net/iroh/Cargo.lock"
FIRST_FIXED_VERSION = (1, 6, 0)
NETWORKING_CRATES = ("iroh", "iroh-relay")
ENTRY = re.compile(r'^\[\[package\]\]\nname = "([^"]+)"\nversion = "(\d+)\.(\d+)\.(\d+)', re.MULTILINE)


def locked_versions(crate):
    text = LOCK.read_text(encoding="utf-8")
    return [tuple(int(number) for number in numbers)
            for name, *numbers in ENTRY.findall(text) if name == crate]


class TransportLockTests(unittest.TestCase):
    def test_the_lock_names_the_quic_protocol_crate(self):
        self.assertTrue(locked_versions("noq-proto"))

    def test_every_locked_quic_protocol_crate_holds_the_forged_packet_fix(self):
        for version in locked_versions("noq-proto"):
            with self.subTest(version=version):
                self.assertGreaterEqual(version, FIRST_FIXED_VERSION)

    def test_the_locked_networking_crates_hold_the_hostile_relay_fixes(self):
        for crate in NETWORKING_CRATES:
            versions = locked_versions(crate)
            with self.subTest(crate=crate, versions=versions):
                self.assertTrue(versions)
                self.assertGreaterEqual(min(versions), FIRST_FIXED_VERSION)


if __name__ == "__main__":
    unittest.main()
