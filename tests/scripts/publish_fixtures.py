import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile
from unittest import mock
from urllib.parse import unquote
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import launcher_file
import minisign_fixtures
import payload
from feed_proxy import repository
from publish_release import CI_LAUNCHER_JOBS, RELEASE_ROWS
from release import digest, make_payload

SECTIONS_VECTORS = json.loads((ROOT / "tests" / "scripts" / "data" / "launcher" / "sections-vectors.json")
                              .read_text(encoding="utf-8"))
PROGRAMS = {payload.WINDOWS_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["pe"]),
            payload.LINUX_PLATFORM: bytes.fromhex(SECTIONS_VECTORS["programs"]["elf"])}
EXECUTABLES = {payload.WINDOWS_PLATFORM: "gauntlet.exe", payload.LINUX_PLATFORM: "gauntlet"}
FIRST_BETA = "v1.0.0-beta"
GREEN_RUN = "1\tcompleted\tsuccess\n"
GREEN_JOBS = "".join(f"{job}\tsuccess\n" for job in CI_LAUNCHER_JOBS)
REPOSITORY = repository(ROOT)
STAND_IN_KEYS = (minisign_fixtures.public_line(minisign_fixtures.OFFLINE_STAND_IN),
                 minisign_fixtures.public_line(minisign_fixtures.CI_STAND_IN))


def github(tags=(), run=GREEN_RUN, jobs=GREEN_JOBS, published=(), rows=(), keyrings=None):
    def answer(command, **_):
        joined = " ".join(command)
        if "/jobs" in joined:
            return jobs
        if "workflows/ci.yml" in joined:
            return run
        if command[-1] == ".[].tag_name":
            return "".join(f"{tag}\n" for tag in tags)
        if command[-1] == RELEASE_ROWS:
            return "".join(json.dumps(row) + "\n" for row in rows)
        if "/contents/" in joined:
            tag = unquote(command[-1].rsplit("?ref=", 1)[1])
            return (keyrings or {}).get(tag) or minisign_fixtures.keyring_source(STAND_IN_KEYS)
        return "".join(f"{tag}\t{str(draft).lower()}\n" for tag, draft in published)
    return answer


def asset_row(tag, name, data=b"listed", **changes):
    row = {"name": name, "state": "uploaded", "size": len(data),
           "digest": "sha256:" + hashlib.sha256(data).hexdigest(),
           "browser_download_url": f"https://github.com/{REPOSITORY}/releases/download/{tag}/{name}"}
    row.update(changes)
    return row


def release_row(tag, platforms=payload.RELEASE_PLATFORMS, draft=False, files=None):
    version = tag[1:]
    assets = []
    for platform in platforms:
        for name in (payload.launcher_asset(version, platform), payload.licences_asset(version, platform),
                     payload.checksums_asset(version, platform), payload.signature_asset(version, platform)):
            assets.append(asset_row(tag, name, (files or {}).get(name, name.encode("ascii"))))
    return {"tag_name": tag, "draft": draft, "assets": assets}


def tar_member(name, data=b"", kind=tarfile.REGTYPE, link="", mode=payload.LAUNCHER_MODE):
    info = tarfile.TarInfo(name)
    info.type = kind
    info.size = len(data) if kind == tarfile.REGTYPE else 0
    info.mode = mode
    info.linkname = link
    return info, data


class ReleaseFolderFixture:
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl publish tests ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.tag = FIRST_BETA
        self.version = self.tag[1:]
        for patcher in (mock.patch("publish_release.ROOT", self.root),
                        mock.patch.dict(os.environ, {"GITHUB_OUTPUT": str(self.root / "github-output")})):
            patcher.start()
            self.addCleanup(patcher.stop)
        minisign_fixtures.write_launcher_sources(self.root, STAND_IN_KEYS)
        self.notes = f"# {self.version}\n\n## Added\n\n## Fixed\n\n- A reviewed gameplay fix.\n"
        self.notes_path = self.root / "docs" / "changelog" / "beta" / f"{self.version}.md"
        self.notes_path.parent.mkdir(parents=True)
        self.notes_path.write_text(self.notes, encoding="utf-8")
        self.assets = self.root / "release-assets"
        self.assets.mkdir()
        for platform in payload.RELEASE_PLATFORMS:
            self.write_licences(platform)
            self.ship(platform, self.launcher(platform))

    def asset(self, name):
        return self.assets / name

    def launcher_path(self, platform):
        return self.asset(payload.launcher_asset(self.version, platform))

    def licences_path(self, platform):
        return self.asset(payload.licences_asset(self.version, platform))

    def list_path(self, platform):
        return self.asset(payload.checksums_asset(self.version, platform))

    def signature_path(self, platform):
        return self.asset(payload.signature_asset(self.version, platform))

    def write_licences(self, platform):
        licences = self.licences_path(platform)
        if licences.exists():
            licences.unlink()
        with zipfile.ZipFile(licences, "x") as archive:
            archive.writestr("licenses/project.txt", "GNU GENERAL PUBLIC LICENSE\n")

    def platform_files(self, platform):
        return [self.launcher_path(platform), self.licences_path(platform), self.list_path(platform),
                self.signature_path(platform)]

    def require_platform(self, platform):
        if platform not in payload.RELEASE_PLATFORMS:
            self.skipTest(f"{platform} is not released")

    def runtime(self, platform, version=None, built_for=None, executable=None):
        work = Path(tempfile.mkdtemp(prefix="runtime ", dir=self.root))
        executable = executable or EXECUTABLES[platform]
        files = []
        for name, content in {executable: b"runtime", "VERSION": self.version.encode(),
                              "portable.flag": b"", "data/config.json": b"{}"}.items():
            source = work / "inputs" / name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(content)
            files.append((source, name))
        runtime = work / payload.RUNTIME_SECTION
        make_payload(runtime, files, version or self.version, "test", built_for or platform, executable)
        return runtime

    def launcher(self, platform, program=None, **runtime):
        work = Path(tempfile.mkdtemp(prefix="launcher ", dir=self.root))
        window, headless = work / "window", work / "headless"
        for source in (window, headless):
            source.write_bytes(PROGRAMS[platform] if program is None else program)
        staged = work / "launcher"
        launcher_file.assemble(platform, window, headless, self.runtime(platform, **runtime),
                               staged, bundled=platform == payload.LINUX_PLATFORM)
        return staged

    def ship(self, platform, staged):
        output = self.launcher_path(platform)
        if output.exists():
            output.unlink()
        if platform == payload.LINUX_PLATFORM:
            payload.linux_asset(staged, self.version, output)
        else:
            shutil.copyfile(staged, output)
        self.relist(platform)

    def ship_tar(self, members):
        output = self.launcher_path(payload.LINUX_PLATFORM)
        output.unlink()
        with tarfile.open(output, "x:gz") as archive:
            for info, data in members:
                archive.addfile(info, io.BytesIO(data) if info.isreg() else None)
        self.relist(payload.LINUX_PLATFORM)

    def list_text(self, platform):
        return "".join(f"{digest(path)}  {path.name}\n" for path in self.platform_files(platform)[:2])

    def relist(self, platform, text=None):
        self.list_path(platform).write_bytes((self.list_text(platform) if text is None else text)
                                             .encode("utf-8"))
        self.resign(platform)

    def resign(self, platform, key=minisign_fixtures.CI_STAND_IN, line_end="\n"):
        signature = self.signature_path(platform)
        if signature.exists():
            signature.unlink()
        return minisign_fixtures.sign_list(self.list_path(platform), self.version, key, line_end)

    def refused(self, pattern):
        return self.assertRaisesRegex(ValueError, pattern)
