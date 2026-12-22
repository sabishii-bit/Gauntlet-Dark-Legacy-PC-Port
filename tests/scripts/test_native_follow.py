import hashlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "netplay"))
from native_determinism import ReportError, run_follow
from test_native_determinism import observations, write_rows


class NativeFollowTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.record = self.root / "recording"
        self.calls = []
        self.failure = ""

    def launch(self, args, **kwargs):
        self.calls.append(args)
        leader = "--record" in args
        mode = "--record" if leader else "--follow"
        self.assertEqual(Path(args[args.index(mode) + 1]), self.record)
        self.assertIn("--rows", args)
        if leader:
            self.assertEqual(args[args.index("--before") + 1], "G1,tower")
            self.assertEqual(args[args.index("--stage") + 1], "G1")
            self.record.mkdir()
            (self.record / "opening.json").write_bytes(b"{}")
            if self.failure != "no-journal":
                (self.record / "journal.bin").write_bytes(b"inputs")
        else:
            self.assertIn("--fov-offset", args)
            self.assertEqual(len(self.calls), 2)
            if self.failure == "tamper":
                (self.record / "journal.bin").write_bytes(b"other")
        rows = observations(cadence=int(args[args.index("--render-every") + 1]))
        rows[0].update(simulation="NativeRollbackDriver", initialization="stage-opening-v1",
                       input_delivery="journal", players=1)
        if not leader:
            if self.failure == "wrong-owner":
                rows[1]["subsystems"]["party"] = "e" * 64
            if self.failure == "wrong-schema":
                rows[0]["initialization"] = "native-defaults-v1"
            if self.failure == "wrong-assets":
                rows[0]["assets_digest"] = "c" * 64
        write_rows(Path(args[args.index("--report") + 1]), rows)
        return subprocess.CompletedProcess(args, 1 if self.failure == mode else 0)

    def follow(self, chain="g1-tower-g1", ticks=3):
        with patch("native_determinism.subprocess.run", side_effect=self.launch):
            return run_follow("probe", self.root, chain=chain, ticks=ticks, players=1,
                              workload="idle", render_every=[0, 1], timeout=30)

    def test_three_hour_journal_limit_matches_native_probe(self):
        with self.assertRaisesRegex(ReportError, "Invalid journal probe workload"):
            self.follow(ticks=648_001)
        self.assertEqual(self.calls, [])
        self.failure = "--record"
        with self.assertRaisesRegex(ReportError, "leader probe failed"):
            self.follow(ticks=648_000)
        self.assertEqual(len(self.calls), 1)
        command = self.calls[0]
        self.assertEqual(command[command.index("--ticks") + 1], "648000")

    def test_one_leader_then_one_cold_replay_with_immutable_record(self):
        report = self.follow()
        self.assertEqual(report["status"], "observed-equal")
        self.assertEqual(report["metadata"]["chain"], "g1-tower-g1")
        self.assertEqual(report["metadata"]["recorded_sha256"]["journal.bin"],
                         hashlib.sha256(b"inputs").hexdigest())
        self.assertEqual(report["render_every"], [0, 1])
        with self.assertRaises(ReportError):
            self.follow()
        self.assertEqual(len(self.calls), 2)

    def test_chain_validation_precedes_either_process(self):
        for chain in ("", "g1", "../g1", "-g1", "tower--g1", "tower-g0", "tower-g1-a/"):
            with self.subTest(chain=chain), self.assertRaises(ReportError):
                self.follow(chain)
        self.assertEqual(self.calls, [])

    def test_bad_leader_never_launches_follower(self):
        for failure in ("--record", "no-journal"):
            with self.subTest(failure=failure):
                self.assert_failed(failure, 1)

    def test_crash_mismatch_or_mutated_record_fails(self):
        for failure in ("--follow", "wrong-owner", "wrong-schema", "wrong-assets", "tamper"):
            with self.subTest(failure=failure):
                self.assert_failed(failure, 2)

    def assert_failed(self, failure, calls):
        self.root = self.record.parent / failure
        self.root.mkdir()
        self.record = self.root / "recording"
        self.calls.clear()
        self.failure = failure
        with self.assertRaises(ReportError):
            self.follow()
        self.assertEqual(len(self.calls), calls)
