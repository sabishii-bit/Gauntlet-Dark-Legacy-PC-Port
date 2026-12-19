import contextlib
import io
from pathlib import Path
import re
import shlex
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import minisign_adapter
import publish_release
from test_launcher_entry import workflow_jobs

WORKFLOW = ROOT / ".github" / "workflows" / "release.yml"
TAG_ONLY = "github.event_name == 'push' && startsWith(github.ref, 'refs/tags/')"
LAUNCHERS_GATE = ("${{ !cancelled() && needs.preflight.result == 'success' && "
                  "(needs.signing.result == 'success' || needs.signing.result == 'skipped') }}")
LIVE_GATE = "${{ !cancelled() && needs.publish.outputs.attempted == 'true' }}"
SECRETS = {"RELEASE_SIGNING_KEY": "${{ secrets.RELEASE_SIGNING_KEY }}",
           "RELEASE_SIGNING_PASSWORD": "${{ secrets.RELEASE_SIGNING_PASSWORD }}"}
PUBLISHING = {"GH_TOKEN": "${{ github.token }}", "RELEASE_TAG": "${{ github.ref_name }}"}
PINNED = re.compile(r"^actions/[a-z-]+@[0-9a-f]{40}$")
SIGNING_JOBS = ("signing", "sign")


def uses(job):
    return [step["uses"] for step in job["steps"] if "uses" in step]


def runs(job):
    return [step for step in job["steps"] if "run" in step]


class ReleaseSigningWorkflowTests(unittest.TestCase):
    def setUp(self):
        self.jobs = workflow_jobs("release.yml")
        self.text = WORKFLOW.read_text(encoding="utf-8")

    def test_the_jobs_run_in_order_from_the_key_check_to_the_live_check(self):
        self.assertEqual(list(self.jobs), ["preflight", "signing", "launchers", "sign", "publish", "live-check"])
        self.assertNotIn("needs", self.jobs["signing"])
        self.assertEqual(self.jobs["launchers"]["needs"], "[preflight, signing]")
        self.assertEqual(self.jobs["launchers"]["if"], LAUNCHERS_GATE)
        self.assertEqual(self.jobs["sign"]["needs"], "launchers")
        self.assertEqual(self.jobs["publish"]["needs"], "sign")
        self.assertEqual(self.jobs["live-check"]["needs"], "publish")
        self.assertEqual(self.jobs["live-check"]["if"], LIVE_GATE)
        for name in ("signing", "sign", "publish"):
            self.assertEqual(self.jobs[name]["if"], TAG_ONLY)

    def test_the_key_check_signs_scratch_lists_with_the_stored_key_alone(self):
        job = self.jobs["signing"]
        self.assertEqual(job["environment"], "release-signing")
        self.assertEqual(job["runs-on"], "ubuntu-24.04")
        step, = runs(job)
        self.assertEqual(step["run"], "python scripts/release/minisign_adapter.py self-test")
        self.assertEqual(step["env"], SECRETS)
        self.assertLessEqual(int(job["timeout-minutes"]), 15)

    def test_the_lists_are_signed_in_a_job_of_their_own_and_handed_on_as_an_artifact(self):
        job = self.jobs["sign"]
        self.assertEqual(job["environment"], "release-signing")
        self.assertNotIn("permissions", job)
        checkout, download, signing, upload = job["steps"]
        self.assertEqual(download["with"], {"pattern": "launcher-*", "path": "release-assets",
                                            "merge-multiple": "true"})
        self.assertEqual(signing["run"],
                         "python scripts/release/minisign_adapter.py sign --release-folder release-assets")
        self.assertEqual(signing["env"], {"RELEASE_TAG": "${{ github.ref_name }}", **SECRETS})
        self.assertTrue(upload["uses"].startswith("actions/upload-artifact@"))
        self.assertEqual(upload["with"], {"name": "release-signatures", "path": "release-assets/*.sig",
                                          "if-no-files-found": "error", "retention-days": "14"})

    def test_publication_holds_the_write_token_but_never_the_key(self):
        job = self.jobs["publish"]
        self.assertNotIn("environment", job)
        self.assertEqual(job["permissions"], {"contents": "write"})
        self.assertEqual(job["outputs"], {"attempted": "${{ steps.publish.outputs.attempted }}"})
        checkout, launchers, signatures, publish = job["steps"]
        self.assertEqual(launchers["with"]["pattern"], "launcher-*")
        self.assertEqual(signatures["with"], {"name": "release-signatures", "path": "release-assets"})
        self.assertEqual(publish["id"], "publish")
        self.assertEqual(publish["run"], "python scripts/release/publish_release.py")
        self.assertEqual(publish["env"], PUBLISHING)

    def test_the_live_check_reads_the_built_files_without_the_key_or_a_write_token(self):
        job = self.jobs["live-check"]
        self.assertNotIn("environment", job)
        self.assertNotIn("permissions", job)
        downloads = [step["with"] for step in job["steps"] if "download-artifact" in step.get("uses", "")]
        self.assertEqual([settings.get("pattern") or settings.get("name") for settings in downloads],
                         ["launcher-*", "release-signatures"])
        step, = runs(job)
        self.assertEqual(step["run"], "python scripts/release/publish_release.py --check-live")
        self.assertEqual(step["env"], PUBLISHING)
        self.assertGreater(int(job["timeout-minutes"]) * 60, publish_release.LIVE_DEADLINE + 10 * 60)

    def test_only_the_signing_jobs_see_the_key_and_they_run_pinned_actions_alone(self):
        for name, job in self.jobs.items():
            with self.subTest(job=name):
                mentions = "secrets." in repr(job)
                self.assertEqual(mentions, name in SIGNING_JOBS)
                self.assertEqual("environment" in job, name in SIGNING_JOBS)
                self.assertEqual(job.get("permissions", {}).get("contents") == "write", name == "publish")
                if name in SIGNING_JOBS:
                    self.assertTrue(all(PINNED.match(action) for action in uses(job)), uses(job))
                    checkout = job["steps"][0]
                    self.assertTrue(checkout["uses"].startswith("actions/checkout@"))
                    self.assertEqual(checkout["with"], {"persist-credentials": "false"})
                    self.assertFalse(any("cache" in action for action in uses(job)))
                    for step in runs(job):
                        self.assertNotIn("GH_TOKEN", step.get("env", {}))
        self.assertNotIn("secrets.", self.text.split("\n  signing:\n", 1)[0])

    def test_every_signing_and_publishing_command_the_workflow_runs_is_one_its_script_accepts(self):
        commands = re.findall(r"run: python scripts/release/(minisign_adapter|publish_release)\.py(.*)$",
                              self.text, re.MULTILINE)
        self.assertEqual(sorted({script for script, _ in commands}), ["minisign_adapter", "publish_release"])
        for script, arguments in commands:
            module = {"minisign_adapter": minisign_adapter, "publish_release": publish_release}[script]
            argv = shlex.split(arguments)
            with self.subTest(command=f"{script} {arguments}"):
                with mock.patch.object(sys, "argv", [script]), contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as stop:
                    module.main([*argv, "--help"])
                self.assertEqual(stop.exception.code, 0)


if __name__ == "__main__":
    unittest.main()
