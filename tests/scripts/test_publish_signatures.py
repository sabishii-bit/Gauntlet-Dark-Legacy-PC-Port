import json
import os
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
from feed_proxy import FeedProxy, FeedRefused, repository
from keyring_proxy import key_id
import minisign_fixtures
from minisign_fixtures import CI_STAND_IN, OFFLINE_STAND_IN, TEST_KEY, keyring_source, public_line
import payload
from publish_fixtures import (REPOSITORY, STAND_IN_KEYS, ReleaseFolderFixture, asset_row, github,
                              release_row)
from publish_release import (ATTEMPTED_OUTPUT, RELEASE_ROWS, main as publish_main,
                             require_ci_key_trusted, validated_assets)

RETAINED = ("v1.0.0-beta", "v1.0.1-beta")
NEW_TAG = "v1.0.2-beta"
SPARE_STAND_IN = (b"gdl spare stand-in key, not real", b"GDL-SPAR")


class PublishSignatureTests(ReleaseFolderFixture, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.output = Path(os.environ["GITHUB_OUTPUT"])
        self.notes_path.with_name(f"{NEW_TAG[1:]}.md").write_text(
            self.notes.replace(self.version, NEW_TAG[1:]), encoding="utf-8")

    def publish(self, argv=(), answer=None, tag=None):
        tag = tag or self.tag
        environment = {"GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{tag}", "RELEASE_TAG": tag,
                       "GITHUB_SHA": "abc123"}
        with mock.patch.dict(os.environ, environment), mock.patch(
                "publish_release.validate_tag", return_value=tag), mock.patch(
                "publish_release.subprocess.check_output", side_effect=answer or github()) as query, mock.patch(
                "publish_release.subprocess.run") as run:
            try:
                publish_main(list(argv))
            finally:
                self.queries = [call.args[0] for call in query.call_args_list]
                self.commands = [call.args[0] for call in run.call_args_list]

    def creates(self):
        return [command for command in self.commands if command[:3] == ["gh", "release", "create"]]

    def test_both_signatures_are_published_beside_their_lists(self):
        assets = validated_assets(self.assets, self.tag)
        self.assertEqual([path.name for path in assets[2:4]],
                         [payload.checksums_asset(self.version, payload.RELEASE_PLATFORMS[0]),
                          payload.signature_asset(self.version, payload.RELEASE_PLATFORMS[0])])
        self.publish()
        create, = self.creates()
        self.assertEqual(create[create.index("--notes-file") + 2:], [str(path) for path in assets])

    def test_a_missing_signature_publishes_nothing(self):
        for platform in payload.RELEASE_PLATFORMS:
            with self.subTest(platform=platform):
                self.signature_path(platform).unlink()
                with self.refused("Missing release assets: " + payload.signature_asset(self.version, platform)):
                    self.publish()
                self.assertEqual(self.commands, [])
                self.assertFalse(self.output.exists())
                self.resign(platform)

    def test_only_a_signature_by_the_ci_key_of_release_keys_publishes(self):
        platform = payload.RELEASE_PLATFORMS[-1]
        name = payload.signature_asset(self.version, platform)
        for key in (OFFLINE_STAND_IN, TEST_KEY):
            with self.subTest(key=key[1]):
                self.resign(platform, key)
                with self.refused(f"Invalid release signature {name}: signed by no key this launcher trusts"):
                    self.publish()
                self.assertEqual(self.creates(), [])
        self.resign(platform, CI_STAND_IN, line_end="\r\n")
        self.assertEqual(len(validated_assets(self.assets, self.tag)), 8)

    def test_a_signature_of_another_release_platform_or_list_is_refused(self):
        platform, other = payload.RELEASE_PLATFORMS
        listed = self.list_path(platform).read_bytes()
        signature = self.signature_path(platform)
        name = self.list_path(platform).name
        for comment, detail in (
                (minisign_fixtures.trusted_comment(name, "1.0.0-beta.1"), 'gives the version "1.0.0-beta.1"'),
                (minisign_fixtures.trusted_comment(self.list_path(other).name, self.version), "gives the file"),
                (minisign_fixtures.trusted_comment(name, self.version) + "\thashed", "no key and value")):
            with self.subTest(detail=detail):
                signature.write_bytes(minisign_fixtures.signature(CI_STAND_IN, listed, comment).encode("utf-8"))
                with self.refused(f"Invalid release signature {signature.name}: .*{detail}"):
                    validated_assets(self.assets, self.tag)
        self.resign(platform)
        signature.write_bytes(self.signature_path(other).read_bytes())
        with self.refused(f"Invalid release signature {signature.name}: it does not verify"):
            validated_assets(self.assets, self.tag)

    def test_legacy_empty_tampered_or_oversized_signatures_are_refused(self):
        platform = payload.RELEASE_PLATFORMS[0]
        signature = self.signature_path(platform)
        listed = self.list_path(platform)
        legacy = minisign_fixtures.signature(CI_STAND_IN, listed.read_bytes(),
                                             minisign_fixtures.trusted_comment(listed.name, self.version),
                                             legacy=True)
        good = self.resign(platform).read_bytes()
        tampered = bytearray(good)
        tampered[good.index(b"\ntrusted comment: ") - 5] ^= 1
        for label, data, message in (
                ("legacy", legacy.encode("utf-8"), "legacy signature"),
                ("empty", b"", "holds 0 bytes"),
                ("tampered", bytes(tampered), f"Invalid release signature {signature.name}"),
                ("oversized", good + b"\n" * (64 << 10), "more than 65536 bytes")):
            with self.subTest(label=label):
                signature.write_bytes(data)
                with self.refused(message):
                    self.publish()
                self.assertEqual(self.commands, [])
                self.assertFalse(self.output.exists())

    def test_the_attempt_is_recorded_before_the_release_is_created(self):
        def create(command, **_):
            self.assertEqual(self.output.read_text(encoding="utf-8"), ATTEMPTED_OUTPUT)
            raise RuntimeError("the connection broke")
        with mock.patch.dict(os.environ, {"GITHUB_EVENT_NAME": "push", "GITHUB_REF": f"refs/tags/{self.tag}",
                                          "RELEASE_TAG": self.tag, "GITHUB_SHA": "abc"}), mock.patch(
                "publish_release.validate_tag", return_value=self.tag), mock.patch(
                "publish_release.subprocess.check_output", side_effect=github()), mock.patch(
                "publish_release.subprocess.run", side_effect=create), self.assertRaises(RuntimeError):
            publish_main([])
        self.assertEqual(self.output.read_text(encoding="utf-8"), ATTEMPTED_OUTPUT)
        self.output.unlink()
        self.publish(["--check"])
        self.assertFalse(self.output.exists())
        with mock.patch.dict(os.environ, {"GITHUB_OUTPUT": ""}):
            self.publish()
        self.assertEqual(len(self.creates()), 1)

    def test_preflight_refuses_a_reshaped_keyring_before_any_remote_operation(self):
        keyring = self.root / "src/launcher/crates/gdl-release/src/keyring.rs"
        for lines, message in ((STAND_IN_KEYS[:1], "holds 1 release keys"),
                               ((STAND_IN_KEYS[0], public_line(TEST_KEY)), "the tests' own key")):
            with self.subTest(message=message):
                keyring.write_text(keyring_source(lines), encoding="utf-8")
                with self.refused(message):
                    self.publish(["--check"])
                self.assertEqual(self.queries, [])
        keyring.unlink()
        with self.assertRaises(FileNotFoundError):
            self.publish(["--check"])
        self.assertEqual(self.queries, [])

    def test_preflight_reads_every_published_new_line_releases_keyring(self):
        rows = [release_row(tag) for tag in RETAINED]
        rows += [release_row("v1.0.3-beta", draft=True), {"tag_name": "v4.0.0-alpha.3", "draft": False,
                                                          "assets": []}, {"tag_name": "nightly", "draft": False}]
        self.publish(["--check"], github(rows=rows), tag=NEW_TAG)
        keyrings = [query[-1] for query in self.queries if "/contents/" in " ".join(query)]
        self.assertEqual(keyrings, [f"repos/{{owner}}/{{repo}}/contents/src/launcher/crates/gdl-release/src/"
                                    f"keyring.rs?ref={tag}" for tag in RETAINED])
        self.assertTrue(all("Accept: application/vnd.github.raw+json" in query
                            for query in self.queries if "/contents/" in " ".join(query)))
        self.assertIn(RELEASE_ROWS, self.queries[1])
        self.assertTrue(any("head_sha=abc123" in part for query in self.queries[4:] for part in query))

    def test_preflight_refuses_while_installed_launchers_would_refuse_the_ci_key(self):
        rows = [release_row(tag) for tag in RETAINED]
        impostor = public_line((OFFLINE_STAND_IN[0], CI_STAND_IN[1]))
        for keys in ((STAND_IN_KEYS[0],), (STAND_IN_KEYS[0], public_line(SPARE_STAND_IN)),
                     (impostor, public_line(SPARE_STAND_IN))):
            keyrings = {RETAINED[1]: keyring_source(keys)}
            with self.subTest(keys=keys), self.refused(
                    f"Launchers of {RETAINED[1]} would refuse what CI signs: their keyring lacks the CI key "
                    f"{key_id(STAND_IN_KEYS[1])}"):
                self.publish(["--check"], github(rows=rows, keyrings=keyrings), tag=NEW_TAG)
            self.assertFalse(any("ci.yml" in " ".join(query) for query in self.queries))
        require_ci_key_trusted(STAND_IN_KEYS[1], [(tag, STAND_IN_KEYS) for tag in RETAINED])
        require_ci_key_trusted(STAND_IN_KEYS[1], [("v9", (public_line(TEST_KEY), STAND_IN_KEYS[1]))])

    def test_preflight_refuses_while_a_published_release_is_unsound_on_either_platform(self):
        tag = RETAINED[0]
        version = tag[1:]
        for platform in payload.RELEASE_PLATFORMS:
            signature = payload.signature_asset(version, platform)
            for label, change in (
                    ("missing", lambda assets: [asset for asset in assets if asset["name"] != signature]),
                    ("not uploaded", lambda assets: [dict(asset, state="new") if asset["name"] == signature
                                                     else asset for asset in assets]),
                    ("empty", lambda assets: [dict(asset, size=0) if asset["name"] == signature
                                              else asset for asset in assets]),
                    ("too large", lambda assets: [dict(asset, size=(64 << 10) + 1) if asset["name"] == signature
                                                  else asset for asset in assets]),
                    ("no digest", lambda assets: [dict(asset, digest=None) if asset["name"] == signature
                                                  else asset for asset in assets]),
                    ("elsewhere", lambda assets: [dict(asset, browser_download_url="https://example.com/x")
                                                  if asset["name"] == signature else asset for asset in assets])):
                row = release_row(tag)
                row["assets"] = change(row["assets"])
                with self.subTest(platform=platform, label=label), self.refused(
                        f"Release {tag} has no sound {signature}, so launchers below it cannot check"):
                    self.publish(["--check"], github(rows=[row, release_row(RETAINED[1])]), tag=NEW_TAG)
                self.assertFalse(any("ci.yml" in " ".join(query) for query in self.queries))

    def test_preflight_passes_over_drafts_alphas_and_platforms_a_release_does_not_ship(self):
        unsigned = release_row(RETAINED[0])
        unsigned["assets"] = [asset for asset in unsigned["assets"] if not asset["name"].endswith(".sig")]
        rows = [dict(unsigned, draft=True), release_row(RETAINED[1], platforms=payload.RELEASE_PLATFORMS[:1]),
                {"tag_name": "v4.0.0-alpha.3", "draft": False,
                 "assets": [asset_row("v4.0.0-alpha.3", "GauntletDarkLegacy-4.0.0-alpha.3-windows-x64-runtime.zip")]}]
        with mock.patch("builtins.print") as shown:
            self.publish(["--check"], github(rows=rows), tag=NEW_TAG)
        shown.assert_called_once_with(f"Eligible new release: {NEW_TAG}")
        self.assertEqual([query[-1].rsplit("?ref=", 1)[1] for query in self.queries if "/contents/" in query[-1]],
                         [RETAINED[1]])

    def test_the_feed_rules_follow_the_launchers_scan(self):
        feed = FeedProxy(REPOSITORY)
        platform = payload.LINUX_PLATFORM
        build = "v1.0.0+build.1"
        row = release_row(build)
        for asset in row["assets"]:
            asset["browser_download_url"] = asset["browser_download_url"].replace("+", "%2B")
        self.assertEqual([release.tag for release in feed.releases([row], platform)], [build])
        launcher = payload.launcher_asset(build[1:], platform)
        for label, change, refused in (
                ("no assets", lambda row: row.pop("assets"), None),
                ("assets of null", lambda row: row.update(assets=None), "lists its assets in no list"),
                ("twice", lambda row: row["assets"].append(dict(row["assets"][-1])), "more than once"),
                ("upper-case digest", lambda row: row["assets"][-1].update(
                    digest=row["assets"][-1]["digest"].upper().replace("SHA256", "sha256")), "no sound"),
                ("size as text", lambda row: row["assets"][-1].update(size="7"), "no sound"),
                ("size true", lambda row: row["assets"][-1].update(size=True), "no sound"),
                ("query", lambda row: row["assets"][-1].update(
                    browser_download_url=row["assets"][-1]["browser_download_url"] + "?x"), "no sound"),
                ("bad escape", lambda row: row["assets"][-1].update(
                    browser_download_url=row["assets"][-1]["browser_download_url"] + "%G1"), "no sound"),
                ("another host", lambda row: row["assets"][-1].update(
                    browser_download_url=row["assets"][-1]["browser_download_url"].replace(
                        "github.com", "github.com.example")), "no sound"),
                ("draft as text", lambda row: row.update(draft="false"), None),
                ("tag without v", lambda row: row.update(tag_name=build[1:]), None)):
            row = json.loads(json.dumps(release_row(build)))
            row["assets"] = [asset for asset in row["assets"] if payload.WINDOWS_PLATFORM not in asset["name"]]
            change(row)
            with self.subTest(label=label):
                if refused is None:
                    self.assertEqual(feed.releases([row], platform), [])
                else:
                    with self.assertRaisesRegex(FeedRefused, refused):
                        feed.releases([row], platform)
        listed = release_row(build)
        self.assertEqual(feed.releases([listed], platform)[0].launcher.name, launcher)

    def test_the_repository_is_the_one_the_launcher_reads(self):
        self.assertEqual(repository(ROOT), "sabishii-bit/Gauntlet-Dark-Legacy-PC-Port")
        names = self.root / "src/launcher/crates/gdl-release/src/names.rs"
        names.write_text("pub const REPOSITORY: &str = concat!(\"a\", \"/b\");\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "does not name the launcher's repository"):
            repository(self.root)


if __name__ == "__main__":
    unittest.main()
