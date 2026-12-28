import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOCK = ROOT / "src/engine/net/iroh/Cargo.lock"
FIRST_FIXED_VERSION = (1, 6, 0)
ENTRY = re.compile(r'^\[\[package\]\]\nname = "noq-proto"\nversion = "(\d+)\.(\d+)\.(\d+)', re.MULTILINE)


def locked_versions():
    text = LOCK.read_text(encoding="utf-8")
    return [tuple(int(number) for number in numbers) for numbers in ENTRY.findall(text)]


class TransportLockTests(unittest.TestCase):
    def test_the_lock_names_the_quic_protocol_crate(self):
        self.assertTrue(locked_versions())

    def test_every_locked_quic_protocol_crate_holds_the_forged_packet_fix(self):
        for version in locked_versions():
            with self.subTest(version=version):
                self.assertGreaterEqual(version, FIRST_FIXED_VERSION)


if __name__ == "__main__":
    unittest.main()
