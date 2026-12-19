"""CI-only publication of each platform's verified launcher file, licences and checksum list;
never overwrite an existing release.

Once a version is published, only the RETAINED_RELEASES highest-ranked releases stay on GitHub,
every new-line release ranking above the closed alpha line: every other release is deleted, its
tag kept, so the releases page holds the versions worth downloading.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import time
from urllib.parse import quote

from release import ROOT, digest, validate_tag
from feed_proxy import FeedProxy, repository
from keyring_proxy import KEYRING_SOURCE, KeyringProxy, SignatureRefused, compiled_keys, key_id, release_keys
import launcher_file
import payload
from payload import SEMVER, is_prerelease, version_order

RETAINED_RELEASES = 10
ALPHA_TAGS = frozenset({
    "v0.1.0-alpha.1", "v0.1.0-alpha.2", "v0.1.0-alpha.3", "v0.1.1-alpha.3", "v0.1.2-alpha.3",
    "v0.1.3-alpha.3", "v0.1.4-alpha.3", "v0.1.6-alpha.3", "v1.0.0-alpha.3", "v1.1.0-alpha.3",
    "v1.1.1-alpha.3", "v1.2.0-alpha.3", "v1.3.0-alpha.3", "v1.3.1-alpha.3", "v1.3.2-alpha.3",
    "v1.3.3-alpha.3", "v1.4.0-alpha.3", "v1.4.1-alpha.3", "v1.4.2-alpha.3", "v1.4.3-alpha.3",
    "v2.0.0-alpha.3", "v2.0.1-alpha.3", "v2.1.0-alpha.3", "v2.1.1-alpha.3", "v2.2.0-alpha.3",
    "v3.0.0-alpha.3", "v4.0.0-alpha.3"})
ALPHA_ORDERS = frozenset(version_order(tag) for tag in ALPHA_TAGS)
ALPHA_RUNTIME = re.compile(r"GauntletDarkLegacy-.*-runtime\.zip", re.IGNORECASE)
CHANNEL = re.compile(r"[A-Za-z]+")
MAX_LIST_LEN = 64 << 10
LIST_LINE = re.compile(r"(?P<digest>[0-9a-f]{64})  (?P<name>[A-Za-z0-9._+-]{1,255})\r?\n")
PROGRAM_MAGIC = {payload.WINDOWS_PLATFORM: payload.IMAGE_DOS_SIGNATURE,
                 payload.LINUX_PLATFORM: payload.ELFMAG}
GAME_EXECUTABLES = {payload.WINDOWS_PLATFORM: "gauntlet.exe", payload.LINUX_PLATFORM: "gauntlet"}
CI_LAUNCHER_JOBS = ("Launcher (windows-latest)", "Launcher (ubuntu-24.04)")
STAGING_PREFIX = "gdl-publish-"
RELEASE_ROWS = ".[] | tojson"
RAW_CONTENT = "Accept: application/vnd.github.raw+json"
ATTEMPTED_OUTPUT = "attempted=true\n"
LIVE_DEADLINE = 65 * 60
LIVE_POLL = 30
RATE_LIMIT_POLL = 120
LAUNCHER_TIMEOUT = 120
RETRIED_CODES = ("net.rateLimited", "net.offline", "net.failed")
RATE_LIMITED = "net.rateLimited"
REFUSAL = re.compile(r"^error: (?P<code>[A-Za-z0-9.]+) \((?P<rule>[^)]*)\): .*$", re.MULTILINE)
XDG_FOLDERS = ("CONFIG", "CACHE", "STATE", "DATA")


def is_alpha(tag):
    order = version_order(tag)
    return order is not None and order in ALPHA_ORDERS


def release_rank(tag):
    return not is_alpha(tag), version_order(tag)


def require_new_version(tag, existing_tags):
    """Published releases and drafts both reserve their version; never reuse or downgrade."""
    candidate = version_order(tag)
    if candidate is None:
        raise ValueError("A release requires a semantic version")
    if is_alpha(tag):
        raise ValueError(f"Release {tag} belongs to the closed alpha line")
    for existing in existing_tags:
        if existing == tag:
            raise ValueError(f"Release {tag} already exists; increment VERSION instead")
        if is_alpha(existing):
            continue
        previous = version_order(existing)
        if previous is not None and candidate <= previous:
            raise ValueError(f"Release {tag} must be newer than existing release {existing}")


def changelog_folder(version):
    match = SEMVER.fullmatch(version)
    if match is None:
        raise ValueError(f"A changelog folder requires a semantic version, not {version!r}")
    if match["prerelease"] is None:
        return ROOT / "docs" / "changelog" / "stable"
    channel = CHANNEL.match(match["prerelease"])
    if channel is None:
        raise ValueError(f"Version {version} has no release channel: its first prerelease "
                         "identifier starts with no letter")
    return ROOT / "docs" / "changelog" / channel[0].lower()


def changelog_file(version, suffix):
    folder = changelog_folder(version)
    name = f"{version}{suffix}"
    for found in sorted((ROOT / "docs" / "changelog").rglob(name)):
        if str(found.parent) != str(folder):
            raise ValueError(f"Changelog file {found} is outside its channel folder {folder}")
    return folder / name


def changelog(tag):
    """Every new release must carry reviewed notes for exactly its version."""
    if not tag.startswith("v") or version_order(tag) is None:
        raise ValueError("A changelog requires a semantic version tag")
    path = changelog_file(tag[1:], ".md")
    try:
        notes = path.read_text(encoding="utf-8").strip()
    except FileNotFoundError as error:
        raise ValueError(f"Missing release changelog: {path}") from error
    heading, _, body = notes.partition("\n")
    if heading != f"# {tag[1:]}" or not body.strip():
        raise ValueError(f"Changelog must have a matching version heading and release notes: {path}")
    sections = []
    has_notes = False
    for line in body.splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith("#"):
            sections.append(line)
        elif not sections:
            raise ValueError(f"Changelog notes must be under Added or Fixed: {path}")
        else:
            has_notes = True
    if sections != ["## Added", "## Fixed"] or not has_notes:
        raise ValueError(f"Changelog must contain only Added and Fixed sections: {path}")
    return notes


def require_green_ci(sha, wait_minutes=90, poll_seconds=60, sleep=time.sleep):
    """The CI workflow must have passed on the exact commit being released. A run still
    going is waited for; none at all, or anything but success, refuses the release."""
    deadline = time.monotonic() + wait_minutes * 60
    while True:
        rows = subprocess.check_output(
            ["gh", "api", f"repos/{{owner}}/{{repo}}/actions/workflows/ci.yml/runs?head_sha={sha}&per_page=20",
             "--jq", ".workflow_runs[] | [.id, .status, (.conclusion // \"\")] | @tsv"],
            cwd=ROOT, text=True).splitlines()
        if not rows:
            raise ValueError(f"No CI run exists for {sha}; push the commit to main and let CI pass first")
        run, status, conclusion = rows[0].split("\t")
        if status == "completed":
            if conclusion == "success":
                require_launcher_jobs(run, sha)
                return
            raise ValueError(f"CI concluded '{conclusion}' for {sha}; a release needs a green run")
        if time.monotonic() >= deadline:
            raise ValueError(f"CI is still '{status}' for {sha} after {wait_minutes} minutes")
        sleep(poll_seconds)


def require_launcher_jobs(run, sha):
    rows = subprocess.check_output(
        ["gh", "api", "--paginate", f"repos/{{owner}}/{{repo}}/actions/runs/{run}/jobs?per_page=100",
         "--jq", ".jobs[] | [.name, (.conclusion // \"\")] | @tsv"],
        cwd=ROOT, text=True).splitlines()
    concluded = {}
    for row in rows:
        name, _, conclusion = row.partition("\t")
        concluded[name] = conclusion
    for job in CI_LAUNCHER_JOBS:
        if concluded.get(job) != "success":
            raise ValueError(f"CI's job '{job}' concluded '{concluded.get(job, 'nothing')}' for {sha}; "
                             "a release needs the launcher's tests to have run on it")


def check_publication():
    """Fail closed before building and again before publishing, without mutating GitHub."""
    if os.environ.get("GITHUB_EVENT_NAME") != "push":
        raise ValueError("Only a pushed version tag may publish; manual runs are build-only")
    tag = validate_tag(os.environ["RELEASE_TAG"])
    if os.environ.get("GITHUB_REF") != f"refs/tags/{tag}":
        raise ValueError("Publication requires the matching version tag, not a branch")
    changelog(tag)
    publication_is_prerelease(tag)
    keys = compiled_keys(ROOT)
    feed = FeedProxy(repository(ROOT))
    # --paginate includes old versions and drafts. Authentication/network failures abort,
    # rather than being mistaken for proof that the version has not been published.
    existing = subprocess.check_output(
        ["gh", "api", "--paginate", "repos/{owner}/{repo}/releases", "--jq", ".[].tag_name"],
        cwd=ROOT, text=True).splitlines()
    require_new_version(tag, existing)
    rows = release_rows()
    for platform in payload.RELEASE_PLATFORMS:
        feed.releases(rows, platform)
    require_ci_key_trusted(keys.ci, installed_keyrings(rows))
    require_green_ci(os.environ["GITHUB_SHA"])
    return tag


def release_rows():
    listed = subprocess.check_output(
        ["gh", "api", "--paginate", "repos/{owner}/{repo}/releases", "--jq", RELEASE_ROWS],
        cwd=ROOT, encoding="utf-8")
    return [json.loads(line) for line in listed.splitlines() if line.strip()]


def installed_keyrings(rows):
    keyrings = []
    for row in rows:
        published = FeedProxy.published(row)
        if published is None or is_alpha(published[0]):
            continue
        tag = published[0]
        source = subprocess.check_output(
            ["gh", "api", "-H", RAW_CONTENT,
             f"repos/{{owner}}/{{repo}}/contents/{KEYRING_SOURCE.as_posix()}?ref={quote(tag, safe='')}"],
            cwd=ROOT, encoding="utf-8")
        keyrings.append((tag, release_keys(source, f"{tag}'s {KEYRING_SOURCE.name}")))
    return keyrings


def require_ci_key_trusted(ci_line, keyrings):
    (ci_id, ci_key), = KeyringProxy.of([ci_line]).keys
    for tag, lines in keyrings:
        if KeyringProxy.of(lines).chosen_key(ci_id) != ci_key:
            raise ValueError(f"Launchers of {tag} would refuse what CI signs: their keyring lacks the CI key "
                             f"{key_id(ci_line)}")


def publication_is_prerelease(tag):
    """An optional version-bound policy separates GitHub status from the build version."""
    path = changelog_file(tag[1:], ".release.json")
    if not path.exists():
        return is_prerelease(tag)
    policy = json.loads(path.read_text(encoding="utf-8"))
    if (not isinstance(policy, dict) or set(policy) != {"version", "prerelease"}
            or policy["version"] != tag[1:] or type(policy["prerelease"]) is not bool):
        raise ValueError(f"Invalid version-bound release policy: {path}")
    return policy["prerelease"]


def retired_releases(rows, keep=RETAINED_RELEASES):
    """The tags of the published releases past the `keep` highest by `release_rank`, lowest last.
    `rows` pair each release's tag with whether it is a draft; drafts are never counted
    nor deleted, and a tag that is not a version is left alone."""
    published = sorted((tag for tag, draft in rows if not draft and version_order(tag) is not None),
                       key=release_rank, reverse=True)
    return published[keep:]


def prune_releases(keep=RETAINED_RELEASES):
    """Deletes every published release past the `keep` highest-ranked, keeping its tag."""
    listed = subprocess.check_output(
        ["gh", "api", "--paginate", "repos/{owner}/{repo}/releases", "--jq",
         ".[] | [.tag_name, (.draft | tostring)] | @tsv"],
        cwd=ROOT, text=True).splitlines()
    rows = []
    for line in listed:
        tag, _, draft = line.partition("\t")
        rows.append((tag, draft == "true"))
    retired = retired_releases(rows, keep)
    for tag in retired:
        subprocess.run(["gh", "release", "delete", tag, "--yes"], cwd=ROOT, check=True)
    return retired


def refuse_alpha_runtime(names):
    for name in names:
        if ALPHA_RUNTIME.fullmatch(name):
            raise ValueError(f"Release assets must never include an alpha runtime archive: {name}")


def platform_assets(version, platform):
    return (payload.launcher_asset(version, platform), payload.licences_asset(version, platform),
            payload.checksums_asset(version, platform), payload.signature_asset(version, platform))


def require_regular_asset(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Release asset {path.name} is not a regular file")
    size = path.stat().st_size
    if not 0 < size <= payload.MAX_SECTION_LEN:
        raise ValueError(f"Release asset {path.name} holds {size} bytes, not 1 byte to 2 GiB")


def checksum_list(path):
    with open(path, "rb") as stream:
        data = stream.read(MAX_LIST_LEN + 1)
    if len(data) > MAX_LIST_LEN:
        raise ValueError(f"Invalid release checksum list {path.name}: more than {MAX_LIST_LEN} bytes")
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        raise ValueError(f"Invalid release checksum list {path.name}: not ASCII") from None
    if not text.endswith("\n"):
        raise ValueError(f"Invalid release checksum list {path.name}: its last line has no line feed")
    entries = {}
    for number, line in enumerate(text[:-1].split("\n"), 1):
        match = LIST_LINE.fullmatch(line + "\n")
        if match is None:
            raise ValueError(f"Invalid release checksum list {path.name}: line {number} is not a "
                             "lowercase SHA-256 digest, two spaces and an asset name")
        if match["name"] in entries:
            raise ValueError(f"Invalid release checksum list {path.name}: line {number} names "
                             f"{match['name']} a second time")
        entries[match["name"]] = match["digest"]
    return entries


def linux_program(path, version, staging):
    member_name = payload.linux_member(version)
    with tarfile.open(path, "r:gz") as archive:
        members = archive.getmembers()
        if (len(members) != 1 or not members[0].isreg() or members[0].name != member_name
                or members[0].mode != payload.LAUNCHER_MODE
                or not 0 < members[0].size <= payload.MAX_SECTION_LEN):
            raise ValueError(f"{path.name} must hold one regular file, {member_name}, "
                             "of mode 0755 and 1 byte to 2 GiB")
        program = staging / member_name
        with archive.extractfile(members[0]) as source, open(program, "xb") as target:
            shutil.copyfileobj(source, target)
    return program


def check_program(program, version, platform):
    magic = PROGRAM_MAGIC[platform]
    with open(program, "rb") as stream:
        if stream.read(len(magic)) != magic:
            raise ValueError(f"{program.name} is not a {platform} program")
    try:
        launcher_file.check_sections(program, version, platform,
                                     bundled=platform == payload.LINUX_PLATFORM)
    except payload.SectionsError:
        raise
    except ValueError as error:
        raise ValueError(f"The runtime disagrees with the {platform} release: {error}") from None
    executable = payload.runtime_build_info(program).get("executable")
    if executable != GAME_EXECUTABLES[platform]:
        raise ValueError(f"The runtime disagrees with the {platform} release: it starts "
                         f"{executable}, not {GAME_EXECUTABLES[platform]}")


def check_launcher(path, version, platform):
    if platform != payload.LINUX_PLATFORM:
        check_program(path, version, platform)
        return
    with payload.temporary_directory(Path(tempfile.gettempdir()), STAGING_PREFIX) as staging:
        check_program(linux_program(path, version, staging), version, platform)


def require_signed(keyring, checksums, signature, version):
    with open(signature, "rb") as stream:
        signed = stream.read(MAX_LIST_LEN + 1)
    try:
        keyring.verify_list(checksums.read_bytes(), checksums.name, version, signed)
    except SignatureRefused as refusal:
        raise ValueError(f"Invalid release signature {signature.name}: {refusal}") from None


def validated_assets(folder, tag):
    """Require both platform packages and their exact checksum inventories before publishing."""
    version = tag[1:]
    keyring = KeyringProxy.of([compiled_keys(ROOT).ci])
    present = sorted(path.name for path in folder.iterdir())
    refuse_alpha_runtime(present)
    expected = {name for platform in payload.RELEASE_PLATFORMS
                for name in platform_assets(version, platform)}
    unexpected = sorted(set(present) - expected)
    if unexpected:
        raise ValueError(f"Unexpected release assets: {', '.join(unexpected)}")
    missing = sorted(expected - set(present))
    if missing:
        raise ValueError(f"Missing release assets: {', '.join(missing)}")
    assets = []
    for platform in payload.RELEASE_PLATFORMS:
        launcher, licences, checksums, signature = (folder / name for name in platform_assets(version, platform))
        for path in (launcher, licences, checksums, signature):
            require_regular_asset(path)
        listed = checksum_list(checksums)
        refuse_alpha_runtime(listed)
        unknown = sorted(set(listed) - {launcher.name, licences.name})
        if unknown:
            raise ValueError(f"Invalid release checksum: {unknown[0]}")
        if set(listed) != {launcher.name, licences.name}:
            raise ValueError(f"Incomplete {platform} release")
        for name, sha in listed.items():
            if digest(folder / name) != sha:
                raise ValueError(f"Invalid release checksum: {name}")
        require_signed(keyring, checksums, signature, version)
        check_launcher(launcher, version, platform)
        assets.extend((launcher, licences, checksums, signature))
    return assets


def record_attempt():
    output = os.environ.get("GITHUB_OUTPUT")
    if output:
        with open(output, "a", encoding="utf-8") as stream:
            stream.write(ATTEMPTED_OUTPUT)


def published_release(rows, feed, tag, folder):
    if not any(FeedProxy.published(row) == (tag, tag[1:]) for row in rows):
        raise ValueError(f"Release {tag} is not published")
    found = {}
    for platform in payload.RELEASE_PLATFORMS:
        release = next((release for release in feed.releases(rows, platform) if release.tag == tag), None)
        if release is None:
            raise ValueError(f"Release {tag} carries no {platform} launcher")
        for asset in (release.launcher, release.checksums, release.signature):
            path = folder / asset.name
            if not path.is_file() or (path.stat().st_size, digest(path)) != (asset.size, asset.sha256):
                raise ValueError(f"The published {asset.name} is not the file CI built and signed")
        found[platform] = release
    print(f"Published {tag}: each platform's launcher, list and signature are the files CI built and signed")
    return found


def require_published_signatures(rows, feed, keys, tag):
    compiled = [(f"the keyring compiled into {tag}", KeyringProxy.of(keys))]
    installed = [(f"the keyring of {older}", KeyringProxy.of(lines)) for older, lines in installed_keyrings(rows)]
    with payload.temporary_directory(Path(tempfile.gettempdir()), STAGING_PREFIX) as staging:
        for platform in payload.RELEASE_PLATFORMS:
            for release in feed.releases(rows, platform):
                into = staging / release.tag / platform
                into.mkdir(parents=True)
                assets = (release.checksums, release.signature)
                subprocess.run(["gh", "release", "download", release.tag,
                                *(part for asset in assets for part in ("--pattern", asset.name)),
                                "--dir", str(into)], cwd=ROOT, check=True)
                for asset in assets:
                    path = into / asset.name
                    if not path.is_file() or (path.stat().st_size, digest(path)) != (asset.size, asset.sha256):
                        raise ValueError(f"The download of {asset.name} of {release.tag} is not GitHub's file")
                listed, signed = ((into / asset.name).read_bytes() for asset in assets)
                for judge, keyring in compiled + (installed if release.tag == tag else []):
                    try:
                        keyring.verify_list(listed, release.checksums.name, release.version, signed)
                    except SignatureRefused as refusal:
                        raise ValueError(f"The published {release.signature.name} of {release.tag} is refused "
                                         f"by {judge}: {refusal}") from None
                print(f"Signed as launchers require: {release.signature.name}")


def feed_report(done):
    if done.returncode == 0:
        return dict(line.split(": ", 1) for line in done.stdout.splitlines() if ": " in line), None
    refusal = REFUSAL.search(done.stderr) if done.returncode == 1 else None
    if refusal is None:
        raise ValueError(f"The published Linux launcher exited {done.returncode}: {done.stderr.strip()}")
    if refusal["code"] not in RETRIED_CODES:
        raise ValueError(f"The published Linux launcher refuses the feed: {refusal[0]}")
    return None, refusal


def require_feed_reads(tag, folder, feed_url, run, sleep, clock):
    version = tag[1:]
    platform = payload.LINUX_PLATFORM
    wanted = {"platform": platform, "running": version, "newer": "no"}
    for field, name in (("launcher", payload.launcher_asset(version, platform)),
                        ("checksums", payload.checksums_asset(version, platform)),
                        ("signature", payload.signature_asset(version, platform))):
        wanted[field] = f"{name} {(folder / name).stat().st_size} {digest(folder / name)}"
    with payload.temporary_directory(Path(tempfile.gettempdir()), STAGING_PREFIX) as staging:
        program = linux_program(folder / payload.launcher_asset(version, platform), version, staging)
        os.chmod(program, payload.LAUNCHER_MODE)
        home = staging / "home"
        environment = {"PATH": os.environ.get("PATH", os.defpath), "LANG": "C.UTF-8", "HOME": str(home),
                       **{f"XDG_{folder_name}_HOME": str(home / folder_name.lower())
                          for folder_name in XDG_FOLDERS}}
        command = [str(program), "--check-feed", *(["--feed", feed_url] if feed_url else [])]
        deadline = clock() + LIVE_DEADLINE
        while True:
            pause, limited = LIVE_POLL, False
            try:
                report, refusal = feed_report(run(command, env=environment, capture_output=True, text=True,
                                                  timeout=LAUNCHER_TIMEOUT, cwd=staging, check=False))
            except subprocess.TimeoutExpired:
                report, last = None, f"no answer within {LAUNCHER_TIMEOUT} s"
            else:
                if report is None:
                    last, limited = refusal[0], refusal["code"] == RATE_LIMITED
                    pause = RATE_LIMIT_POLL if limited else LIVE_POLL
                elif report.get("newest") == version:
                    break
                else:
                    last = f"its newest release is {report.get('newest')}"
            if clock() + pause > deadline:
                raise ValueError(f"The published Linux launcher did not find {tag} in the feed within "
                                 f"{LIVE_DEADLINE // 60} minutes; last: {last}"
                                 + ("; GitHub limits unauthenticated reads, so run this job again later"
                                    if limited else ""))
            sleep(pause)
    for field, value in wanted.items():
        if report.get(field) != value:
            raise ValueError(f"The published Linux launcher reads {field}: {report.get(field)}, not {value}")
    print(f"The published Linux launcher reads the feed and finds {tag} signed")


def check_live(tag, folder, feed_url=None, run=subprocess.run, sleep=time.sleep, clock=time.monotonic):
    keys = compiled_keys(ROOT)
    feed = FeedProxy(repository(ROOT))
    rows = release_rows()
    published_release(rows, feed, tag, folder)
    require_published_signatures(rows, feed, keys, tag)
    require_feed_reads(tag, folder, feed_url, run, sleep, clock)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true", help="check eligibility without publishing")
    modes.add_argument("--check-live", action="store_true",
                       help="read the published release as installed launchers read it")
    parser.add_argument("--feed", help="the loopback feed a test-hooks launcher reads instead of GitHub's")
    args = parser.parse_args(argv)
    if args.feed and not args.check_live:
        parser.error("--feed goes with --check-live")
    if args.check_live:
        check_live(validate_tag(os.environ["RELEASE_TAG"]), ROOT / "release-assets", args.feed)
        return
    tag = check_publication()
    if args.check:
        print(f"Eligible new release: {tag}")
        return
    assets = validated_assets(ROOT / "release-assets", tag)
    prerelease = publication_is_prerelease(tag)
    notes = changelog(tag) + "\n"
    with tempfile.TemporaryDirectory(prefix="gdl-release-notes-") as temporary:
        path = Path(temporary) / "notes.txt"
        path.write_text(notes, encoding="utf-8")
        record_attempt()
        subprocess.run(["gh", "release", "create", tag, "--verify-tag", *(["--prerelease"] if prerelease else ["--latest"]),
                        "--title", f"Gauntlet Dark Legacy {tag}", "--notes-file", str(path),
                        *map(str, assets)], cwd=ROOT, check=True)
    for retired in prune_releases():
        print(f"Retired release {retired}; its tag remains")


if __name__ == "__main__":
    main()
