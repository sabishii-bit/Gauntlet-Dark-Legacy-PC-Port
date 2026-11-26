"""The launcher's update rehearsal: the candidate, a test-hooks build of the headless program at
VERSION's version, installs the game from a synthetic disc, and its installations are updated to
the next version, a test-hooks build of the same program a version above it: through a release
feed served from loopback as GitHub serves its releases list and downloads, by the installed copy
and by a downloaded copy outside the installation, and offline from the next version's launcher
file. Each update stages and probes a changed game, as a real release's does; one that leaves the
running launcher behind hands over to the copy it put in place, which waits for the old one to
exit and sweeps the retired copies.

Every runtime, launcher file, release, feed and image is synthetic, written as the release scripts
write them (release.py's make_payload, payload.py's section table) by launcher_fixtures; no game
data is read, and no request leaves the machine.

The programs are those `python scripts/launcher.py rehearsal-build` builds, each in a folder named
by its version: in the folder GDL_LAUNCHER_REHEARSAL names, a path from the repository's root,
which must hold both, since a named folder that does not fails rather than skips; else in
build/launcher/rehearsal. Without either, the cases that run them skip.
"""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
from typing import Mapping, Sequence
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import launcher
import launcher_fixtures as fixtures
from launcher_fixtures import EXECUTABLE, PLATFORM, WINDOWS, Line, Run, run_launcher

# The variable that names the folder of the rehearsal's programs, as a path from the repository's
# root; and the one that names the fault point a test-hooks build kills itself at, which no run
# here inherits.
REHEARSAL_VARIABLE = "GDL_LAUNCHER_REHEARSAL"
FAULT_VARIABLE = "GDL_LAUNCHER_FAULT"

# The release the candidate is of, the one the rehearsal updates it to, and an alpha release the
# feed lists after it, which the launcher passes over.
CANDIDATE = launcher.VERSION_FILE.read_text(encoding="utf-8").strip()
NEXT = launcher.next_rehearsal_version(CANDIDATE)
ALPHA = "4.0.0-alpha.3"

# The headless program's file in each version's folder, and the features a test-hooks build lists.
PROGRAM = launcher.HEADLESS_PROGRAM
FEATURES = "test-hooks"

# The launcher copy at an installation's top, the launcher's state folder there and what it keeps
# once its jobs are done: the receipt, the disc's file list, the lock and an empty journal folder.
INSTALLED_COPY = "GauntletDarkLegacy-Launcher" + (".exe" if WINDOWS else "")
STATE_DIR = ".gdl-launcher"
RECEIPT_FILE = "receipt.json"
JOURNAL_DIR = "journal"
KEPT_STATE = sorted(["disc-files.json", JOURNAL_DIR, "lock", RECEIPT_FILE])

# The runtime's record of its release, and the disc's icon, which an install sets into the Windows
# executable.
BUILD_INFO = "build-info.json"
DISC_ICON = "carddemo/icon.tpl"

# The phases an install, an update from a feed's release and one from a launcher file go through,
# in turn, as their `phase:` lines name them.
INSTALL_PHASES = ["checkDisc", "prepare", "getRuntime", "copyDiscFiles",
                  *(["personalise"] if WINDOWS else []), "copyLauncher", "checkGame", "publish"]
RELEASE_PHASES = ["checkInstalled", "download", "verifyDownload", "stage", "checkGame", "swap",
                  "cleanup"]
BUNDLED_PHASES = [phase for phase in RELEASE_PHASES if phase != "download"]

# What begins the lines a job's progress is told on: its phases, and their shares done.
PHASE_LINE = "phase: "
PROGRESS_LINES = (PHASE_LINE, "progress: ")

# The lines a new copy ends a hand-over with: how long it waited for the launcher it replaced to
# exit, and what its sweep of the retired copies did.
WAITED = re.compile(r"previous: exited after [0-9]+ ms")
SWEPT = re.compile(r"retired: (?:removed [0-9]+, kept [0-9]+|lockBusy)")

# What an update's run tells of the candidate's copy it moved aside when that copy still runs and
# cannot be removed yet, as on Windows: its retired name, with the staging's random part.
LEFT_RETIRED = re.compile(r"retired: left retired-launcher-" + re.escape(CANDIDATE)
                          + r"-[0-9A-Za-z]{8}\.exe")

# How a launcher asks GitHub's API for the releases list, and for a file; who it says it is.
API_ACCEPT = "application/vnd.github+json"
API_VERSION_HEADER = "x-github-api-version"
API_VERSION = "2026-03-10"
FILE_ACCEPT = "application/octet-stream"
USER_AGENT = f"GauntletDarkLegacy-Launcher/{CANDIDATE}"
CREDENTIAL_HEADERS = ("authorization", "cookie")

# Where the loopback feed serves the list's first page, a release's downloads and their bytes.
LIST_PAGE = f"/repos/{fixtures.REPOSITORY}/releases?per_page={fixtures.PAGE_LEN}&page=1"
DOWNLOADS = f"/{fixtures.REPOSITORY}/releases/download/{fixtures.TAG_PREFIX}{NEXT}/"
STORED = "/assets/"

# How long a run may take from the old copy's exit to the new copy's sweep before it says so, far
# past the few hundredths of a second a hand-over takes; past it the run is flagged, not failed.
HAND_OVER_FLAG_SECONDS = 5

# What the next release's licences hold, a stand-in for the notices a release ships.
LICENCES_MEMBER = "licenses/README.txt"
LICENCES_TEXT = b"The licences of the update rehearsal's next release.\n"

# The mode a launcher file needs to run on Linux, which payload.py's output does not get by itself.
RUNNABLE = 0o755

# How many times, and how many seconds apart, removing the rehearsal's folder is tried while a
# system scanner still holds a file in it for a moment.
REMOVE_TRIES = 20
REMOVE_PAUSE = 0.25


def rehearsal_programs(environment: Mapping[str, str] = os.environ, root: Path = ROOT
                       ) -> tuple[Path, Path] | None:
    """The candidate and next programs: those in the folder REHEARSAL_VARIABLE names in
    `environment`, a path from `root`, which must hold both; else those in build/launcher/rehearsal;
    or None where that folder does not hold both."""
    named = REHEARSAL_VARIABLE in environment
    folder = root / environment[REHEARSAL_VARIABLE] if named else launcher.REHEARSAL
    programs = (folder / CANDIDATE / PROGRAM, folder / NEXT / PROGRAM)
    if all(program.is_file() for program in programs):
        return programs
    if named:
        raise AssertionError(f"{REHEARSAL_VARIABLE} names no folder of the rehearsal's programs: "
                             f"{folder} holds no {CANDIDATE}/{PROGRAM} and {NEXT}/{PROGRAM}")
    return None


def launcher_environment() -> dict[str, str]:
    """The environment every run gets: this process's, without the fault variable in any letter
    case, so that no run is killed but where a test asks it to be."""
    return {name: value for name, value in os.environ.items() if name.upper() != FAULT_VARIABLE}


def launcher_file_name(version: str) -> str:
    """The name of the launcher file of `version` a player downloads: the Windows launcher asset,
    or the one file the Linux asset holds."""
    return fixtures.launcher_asset(version) if WINDOWS else fixtures.linux_member(version)


def let_run(path: Path) -> Path:
    """Lets the file at `path` run as a program, as a download of it is let run: on Linux by its
    mode; Windows runs any program's file as it is."""
    if not WINDOWS:
        os.chmod(path, RUNNABLE)
    return path


def sha256(data: bytes) -> str:
    """The SHA-256 of `data`, in lower-case hexadecimal."""
    return hashlib.sha256(data).hexdigest()


def file_digest(path: Path) -> str:
    """The SHA-256 of the file at `path`, read a block at a time."""
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(fixtures.payload.BLOCK), b""):
            digest.update(block)
    return digest.hexdigest()


def outside_state(root: Path) -> dict[str, str | None]:
    """Every entry of the installation at `root` outside its state folder, by its path from `root`
    with `/` between names: a file's SHA-256, None for a folder. The state folder is never read
    here, so a lock a job holds is never touched."""
    entries: dict[str, str | None] = {}
    for folder, folders, files in os.walk(root):
        here = Path(folder)
        if here == root:
            folders[:] = [name for name in folders if name != STATE_DIR]
        for name in folders:
            entries[(here / name).relative_to(root).as_posix()] = None
        for name in files:
            entries[(here / name).relative_to(root).as_posix()] = file_digest(here / name)
    return entries


def runtime_files(runtime: Path) -> dict[str, bytes]:
    """What each file of the runtime zip at `runtime` holds, by its name there."""
    with zipfile.ZipFile(runtime) as archive:
        return {info.filename: archive.read(info) for info in archive.infolist()
                if not info.is_dir()}


def updated_tree(before: Mapping[str, str | None], old: Mapping[str, bytes],
                 new: Mapping[str, bytes], game: str, copy: str) -> dict[str, str | None]:
    """The entries outside the state folder an update leaves of an installation whose entries were
    `before`, from the runtime of files `old` to that of files `new`: the names `new` lacks gone,
    every name of `new` holding its bytes, the game holding the bytes of SHA-256 `game` and the
    launcher copy those of `copy`."""
    expected = dict(before)
    for name in old.keys() - new.keys():
        del expected[name]
    for name, data in new.items():
        parts = name.split("/")
        for depth in range(1, len(parts)):
            expected["/".join(parts[:depth])] = None
        expected[name] = sha256(data)
    expected[EXECUTABLE] = game
    expected[INSTALLED_COPY] = copy
    return expected


def past_progress(run: Run) -> list[str]:
    """The lines a run, and the copy it handed over to, wrote, but for those that tell a job's
    progress."""
    return [line.text for line in run.out if not line.text.startswith(PROGRESS_LINES)]


def phases(run: Run) -> list[str]:
    """The phases a run's job told it went through, in turn."""
    return [line.text[len(PHASE_LINE):] for line in run.out if line.text.startswith(PHASE_LINE)]


def described(run: Run) -> str:
    """A run's command, exit code and what it wrote, for a failure's message."""
    return (f"{' '.join(run.command)} exited {run.code}; it wrote:\n{run.stdout}"
            f"and on its errors:\n{run.stderr}")


def header(request: fixtures.Request, name: str) -> str | None:
    """The value of the header `name` that `request` carries, its name's letter case aside."""
    return next((value for key, value in request.headers if key.lower() == name), None)


def remove_tree(folder: Path) -> None:
    """Removes `folder` and all it holds, trying again for a moment while a system scanner still
    holds a file in it, as Windows' does a program just run."""
    for attempt in range(REMOVE_TRIES):
        try:
            shutil.rmtree(folder)
            return
        except FileNotFoundError:
            return
        except OSError:
            if attempt + 1 == REMOVE_TRIES:
                raise
            time.sleep(REMOVE_PAUSE)


class RehearsalProgramsTests(unittest.TestCase):
    """The rehearsal finds its programs where they were built, or where it is told to."""

    def test_the_named_folder_must_hold_both_programs(self):
        with tempfile.TemporaryDirectory() as folder:
            built = Path(folder) / "built"
            named = {REHEARSAL_VARIABLE: "built"}
            (built / CANDIDATE).mkdir(parents=True)
            (built / CANDIDATE / PROGRAM).write_bytes(b"candidate")
            with self.assertRaisesRegex(AssertionError, REHEARSAL_VARIABLE):
                rehearsal_programs(named, Path(folder))
            (built / NEXT).mkdir()
            (built / NEXT / PROGRAM).write_bytes(b"next")
            self.assertEqual(rehearsal_programs(named, Path(folder)),
                             (built / CANDIDATE / PROGRAM, built / NEXT / PROGRAM))

    def test_without_the_variable_the_build_folder_is_read(self):
        found = rehearsal_programs({}, Path("unused"))
        built = (launcher.REHEARSAL / CANDIDATE / PROGRAM, launcher.REHEARSAL / NEXT / PROGRAM)
        self.assertEqual(found, built if all(path.is_file() for path in built) else None)


# A program that starts a copy of Python waiting for this one on its own streams, writes
# `handedOver: <its id>` and exits; the copy, once the program has exited and a while has passed,
# writes whether the program's id still names it, `found` or `gone`. The program's arguments are
# the flag that starts the copy without a window, and the copy's own program, WAITING.
HANDING_OVER = """\
import os, subprocess, sys
child = subprocess.Popen([sys.executable, "-c", sys.argv[2], str(os.getpid())],
                         stdin=subprocess.DEVNULL, stdout=sys.stdout, stderr=sys.stderr,
                         creationflags=int(sys.argv[1]))
print(f"handedOver: {child.pid}", flush=True)
"""
WAITING = """\
import os, sys, time
SYNCHRONIZE = 0x00100000  # Windows: the right to wait for a process, the least a handle has
POLL = 0.01  # seconds between the copy's looks for its parent's exit
LATER = 0.5  # seconds the copy lets pass after that exit before it looks for the parent
parent = int(sys.argv[1])
if os.name == "nt":
    import ctypes
    time.sleep(LATER)
    found = bool(ctypes.WinDLL("kernel32").OpenProcess(SYNCHRONIZE, False, parent))
else:
    while os.getppid() == parent:
        time.sleep(POLL)
    time.sleep(LATER)
    try:
        os.close(os.pidfd_open(parent))
        found = True
    except ProcessLookupError:
        found = False
print("found" if found else "gone", flush=True)
"""


class RunnerTests(unittest.TestCase):
    """The rehearsal's runner reaps a run only once the copy it handed over to has let go of its
    streams, so that the copy can still find the run by its id."""

    def test_a_run_is_found_by_the_copy_it_hands_over_to(self):
        # A run that hands over to a copy of its own, which looks for the run by its id once the
        # run has exited, well after this process would have reaped a run it waited for at once.
        run = run_launcher([sys.executable, "-c", HANDING_OVER, str(fixtures.NO_WINDOW), WAITING],
                           launcher_environment())
        self.assertEqual(run.code, 0, described(run))
        self.assertIsNotNone(run.handed_over, described(run))
        self.assertEqual([line.text for line in run.out],
                         [f"handedOver: {run.handed_over}", "found"], described(run))
        self.assertLess(run.exited, run.out[-1].at)


class UpdateRehearsalTests(unittest.TestCase):
    """The candidate installs, then updates an installation to the next release from a loopback
    feed and offline, handing over where it replaced the running launcher."""

    @classmethod
    def setUpClass(cls):
        programs = rehearsal_programs()
        if programs is None:
            raise unittest.SkipTest(f"no rehearsal programs in {launcher.REHEARSAL}: run "
                                    "python scripts/launcher.py rehearsal-build")
        cls.candidate_program, cls.next_program = programs
        cls.environment = launcher_environment()
        cls.work = Path(tempfile.mkdtemp(prefix="gdl-rehearsal-"))
        cls.addClassCleanup(remove_tree, cls.work)
        inputs = cls.work / "inputs"
        inputs.mkdir()

        # The candidate's runtime, whose game is the candidate program, and its launcher file; the
        # next release's, whose game is the next program and whose files change, so that its
        # update stages and probes a new game as a real release's does.
        cls.candidate_runtime = fixtures.runtime(inputs, CANDIDATE, cls.candidate_program)
        cls.next_runtime = fixtures.runtime(inputs, NEXT, cls.next_program, changed=True)
        cls.candidate_file = cls.launcher_file(inputs / "candidate", cls.candidate_program,
                                               cls.candidate_runtime, CANDIDATE)
        cls.next_file = cls.launcher_file(inputs / "next", cls.next_program, cls.next_runtime,
                                          NEXT)
        cls.next_file_digest = file_digest(cls.next_file)
        cls.image = inputs / "game.iso"
        cls.image.write_bytes(fixtures.icon_iso())

        # The next release's assets as the release scripts write them: the launcher asset, the
        # licences, the checksum list of both, and the list's signature, made with the tests' own
        # key by the candidate, which trusts that key alone.
        release = inputs / "release"
        release.mkdir()
        asset = release / fixtures.launcher_asset(NEXT)
        if WINDOWS:
            shutil.copyfile(cls.next_file, asset)
        else:
            fixtures.linux_asset(cls.next_file, NEXT, asset)
        licences = release / fixtures.licences_asset(NEXT)
        with zipfile.ZipFile(licences, "x", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr(LICENCES_MEMBER, LICENCES_TEXT)
        checksums = release / fixtures.checksums_asset(NEXT)
        checksums.write_bytes("".join(f"{file_digest(path)}  {path.name}\n"
                                      for path in (asset, licences)).encode("ascii"))
        signed = cls.run_program(cls.candidate_program, "--sign-test", checksums, NEXT)
        signature = release / fixtures.signature_asset(NEXT)
        if (signed.code, signed.stdout, signed.stderr) != (0, f"signed: {signature}\n", ""):
            raise AssertionError(described(signed))
        cls.release_files = {path.name: path.read_bytes()
                             for path in (asset, licences, checksums, signature)}
        # What an update downloads of the release, in turn: the list, its signature, the asset.
        cls.downloaded = [checksums.name, signature.name, asset.name]

        # The feed: the next release's row, then an alpha release's.
        cls.feed = fixtures.LoopbackFeed()
        cls.addClassCleanup(cls.feed.close)
        rows = [fixtures.release_row(cls.feed.base, NEXT, PLATFORM, cls.release_files),
                fixtures.alpha_row(ALPHA)]
        cls.feed.publish(rows, cls.release_files)

    @classmethod
    def launcher_file(cls, folder: Path, program: Path, runtime: Path, version: str) -> Path:
        """The launcher file of `version`, `program` with `runtime` appended, written into the new
        folder `folder` under the name a player downloads it by, and let run."""
        folder.mkdir()
        output = folder / launcher_file_name(version)
        return let_run(fixtures.launcher_file(program, runtime, output))

    @classmethod
    def run_program(cls, program: Path, *arguments: object) -> Run:
        """Runs `program` with `arguments` without a window, as run_launcher runs a launcher."""
        return run_launcher([program, *arguments], cls.environment)

    def assert_ran(self, run: Run) -> None:
        """Checks that `run` exited 0 and wrote nothing on its errors."""
        self.assertEqual((run.code, run.stderr), (0, ""), described(run))

    def install(self, name: str) -> Path:
        """Installs the game from the image into the new folder `name` of the rehearsal's folder
        with the candidate's launcher file, as a player's first install does, and gives back the
        installation's folder."""
        root = self.work / name
        run = self.run_program(self.candidate_file, "--install", self.image, root)
        self.assert_ran(run)
        self.assertEqual(phases(run), INSTALL_PHASES, described(run))
        self.assertEqual(past_progress(run), [f"installed: {CANDIDATE} into {root}"],
                         described(run))
        return root

    def inspected(self, root: Path, program: Path) -> dict:
        """What `program` reports of the folder at `root`, as JSON."""
        run = self.run_program(program, "--inspect", root, "--json")
        self.assert_ran(run)
        return json.loads(run.stdout)

    def assert_installation(self, root: Path, version: str, runtime: Path,
                            launcher_file: Path) -> str:
        """Checks that the folder at `root` is an installation of `version`, which a launcher of
        that version reports as one of its own, from `runtime`, whose launcher copy holds the
        bytes of `launcher_file`; that its receipt records them; and that the game answers with
        that version. Gives back the SHA-256 of the installed game, which on Windows carries the
        disc's icon and so holds other bytes than the runtime's."""
        program = self.candidate_program if version == CANDIDATE else self.next_program
        report = self.inspected(root, program)
        self.assertEqual((report["state"], report["journals"], report["cleanupPending"]),
                         ("installed", [], False), report)
        self.assertEqual((report["installation"]["version"], report["installation"]["relation"]),
                         (version, "same"), report)
        state = root / STATE_DIR
        self.assertEqual(sorted(os.listdir(state)), KEPT_STATE)
        self.assertEqual(os.listdir(state / JOURNAL_DIR), [])

        files = runtime_files(runtime)
        game = sha256(files[EXECUTABLE])
        installed_game = file_digest(root / EXECUTABLE)
        receipt = json.loads((state / RECEIPT_FILE).read_text(encoding="utf-8"))
        self.assertEqual((receipt["version"], receipt["platform"], receipt["buildInfoSha256"]),
                         (version, PLATFORM, sha256(files[BUILD_INFO])), receipt)
        self.assertEqual(receipt["launcher"], {"name": INSTALLED_COPY,
                                               "sha256": file_digest(launcher_file)}, receipt)
        if WINDOWS:
            # The disc's icon is set into the game, and the receipt records what it became.
            self.assertNotEqual(installed_game, game)
            self.assertEqual(receipt["installedDigests"], {EXECUTABLE: installed_game}, receipt)
            self.assertEqual(receipt["discIcon"]["path"], DISC_ICON, receipt)
            self.assertEqual(receipt["discIcon"]["sha256"], file_digest(root / DISC_ICON),
                             receipt)
            self.assertEqual(receipt["discIcon"]["releaseExecutableSha256"], game, receipt)
        else:
            self.assertEqual(installed_game, game)
            self.assertEqual(receipt["installedDigests"], {}, receipt)
            self.assertNotIn("discIcon", receipt)

        answered = self.run_program(root / EXECUTABLE, "--version")
        self.assert_ran(answered)
        self.assertEqual(answered.stdout, f"{version}\n", described(answered))
        return installed_game

    def assert_updated(self, root: Path, before: Mapping[str, str | None]) -> None:
        """Checks that the installation at `root`, whose entries outside its state folder were
        `before` as the candidate installed it, is now the next release's, as an update of it
        leaves it: the next runtime's files, the next game and the next launcher file's bytes as
        its copy, and nothing more in its state folder than an installation keeps."""
        game = self.assert_installation(root, NEXT, self.next_runtime, self.next_file)
        expected = updated_tree(before, runtime_files(self.candidate_runtime),
                                runtime_files(self.next_runtime), game,
                                file_digest(self.next_file))
        self.assertEqual(outside_state(root), expected)

    def assert_read_as_the_launcher_reads(self, requests: Sequence[fixtures.Request]) -> None:
        """Checks that `requests`, what an update from the feed asked of it, were the list's first
        page alone, then each file the update downloads, redirected once to its bytes; that only
        the list was asked for as an API answer; and that each was sent as the candidate, with no
        credentials."""
        targets = [LIST_PAGE]
        for name in self.downloaded:
            targets += [DOWNLOADS + name, STORED + name]
        self.assertEqual([request.target for request in requests], targets)
        for request in requests:
            listed = request.target == LIST_PAGE
            self.assertEqual(request.method, "GET", request)
            self.assertEqual(header(request, "user-agent"), USER_AGENT, request)
            self.assertEqual(header(request, "accept"), API_ACCEPT if listed else FILE_ACCEPT,
                             request)
            self.assertEqual(header(request, API_VERSION_HEADER), API_VERSION if listed else None,
                             request)
            for name in CREDENTIAL_HEADERS:
                self.assertIsNone(header(request, name), request)

    def assert_handed_over(self, run: Run, lines: Sequence[str]) -> None:
        """Checks that `run`, whose report, the lines past its job's progress, ended with `lines`,
        handed over to a new copy, which waited for it to exit and then swept the retired copies;
        and prints how long the update and the hand-over took, flagging a slow hand-over."""
        handed, previous, swept = lines
        self.assertIsNotNone(run.handed_over, described(run))
        self.assertEqual(handed, f"handedOver: {run.handed_over}", described(run))
        self.assertRegex(previous, WAITED, described(run))
        self.assertRegex(swept, SWEPT, described(run))
        report_times(self.id().rsplit(".", 1)[-1], run)

    def test_the_candidate_and_next_files_check_their_payloads(self):
        # The launcher reads the section table payload.py wrote after a stripped, optimised
        # program, and holds each runtime to its own program's version and platform.
        for launcher_file, version in ((self.candidate_file, CANDIDATE), (self.next_file, NEXT)):
            with self.subTest(version=version):
                run = self.run_program(launcher_file, "--check-payload")
                self.assert_ran(run)
                self.assertEqual(run.stdout, f"Verified {version} ({PLATFORM})\n"
                                             f"Features: {FEATURES}\n", described(run))

    def test_the_candidate_installs(self):
        root = self.install("install")
        self.assert_installation(root, CANDIDATE, self.candidate_runtime, self.candidate_file)
        files = runtime_files(self.candidate_runtime)
        tree = outside_state(root)
        for name, data in files.items():
            if not (WINDOWS and name == EXECUTABLE):
                self.assertEqual(tree.get(name), sha256(data), name)
        self.assertEqual(tree[INSTALLED_COPY], file_digest(self.candidate_file))
        self.assertIsNone(tree["Gauntlet"])
        self.assertIn(DISC_ICON, tree)

    def test_the_installed_copy_updates_from_the_feed_and_hands_over(self):
        root = self.install("feed")
        before = outside_state(root)
        asked = len(self.feed.requests)

        # The installed copy updates its own installation from the feed's release, then hands
        # over to the copy it put in place. On Windows it cannot remove the copy it runs from,
        # and the new copy removes it once it exited; Linux removes a running program's file, so
        # the old copy removes it itself and the new copy finds none.
        run = self.run_program(root / INSTALLED_COPY, "--update", root, "--yes", "--feed",
                               self.feed.base)
        self.assert_ran(run)
        self.assertEqual(phases(run), RELEASE_PHASES, described(run))
        lines = past_progress(run)
        self.assertEqual(len(lines), 6, described(run))
        updated, probed, retired = lines[:3]
        self.assertEqual(updated, f"updated: {CANDIDATE} -> {NEXT} (feed)")
        # The game changed, so the staged one was probed, and it answered.
        self.assertEqual(probed, "probed: staged")
        self.assert_handed_over(run, lines[3:])
        if WINDOWS:
            self.assertRegex(retired, LEFT_RETIRED)
            self.assertEqual(lines[5], "retired: removed 1, kept 0")
        else:
            self.assertEqual(retired, "retired: removed")
            self.assertEqual(lines[5], "retired: removed 0, kept 0")

        self.assert_updated(root, before)
        self.assert_read_as_the_launcher_reads(self.feed.requests[asked:])

    def test_a_downloaded_candidate_updates_from_the_feed_and_hands_over(self):
        # The launcher file a player downloaded, outside the installation, updates it from the
        # feed's release, after which it is older than the installation and so hands over to the
        # copy that release put in place; that copy, of the release it carries, sweeps the
        # retired copies, of which the old one, running from elsewhere, left none.
        root = self.install("downloaded")
        before = outside_state(root)
        downloaded = self.work / "downloads" / self.candidate_file.name
        downloaded.parent.mkdir()
        shutil.copy2(self.candidate_file, downloaded)
        asked = len(self.feed.requests)

        run = self.run_program(downloaded, "--update", root, "--yes", "--feed", self.feed.base)
        self.assert_ran(run)
        self.assertEqual(phases(run), RELEASE_PHASES, described(run))
        lines = past_progress(run)
        self.assertEqual(lines[:3], [f"updated: {CANDIDATE} -> {NEXT} (feed)", "probed: staged",
                                     "retired: removed"], described(run))
        self.assertEqual(len(lines), 6, described(run))
        self.assert_handed_over(run, lines[3:])
        self.assertEqual(lines[5], "retired: removed 0, kept 0")

        self.assert_updated(root, before)
        self.assert_read_as_the_launcher_reads(self.feed.requests[asked:])
        self.assertEqual(file_digest(downloaded), file_digest(self.candidate_file),
                         "the downloaded file changed")

    def test_the_next_file_updates_the_candidate_offline(self):
        # The next release's launcher file, outside the installation, updates it from the runtime
        # it carries, asking no feed, and puts itself in place as the launcher copy. It is as new
        # as the release it installed, so it hands over to nothing; the file itself is unchanged.
        root = self.install("offline")
        before = outside_state(root)
        asked = len(self.feed.requests)

        run = self.run_program(self.next_file, "--update", root, "--yes", "--offline")
        self.assert_ran(run)
        self.assertEqual(phases(run), BUNDLED_PHASES, described(run))
        self.assertEqual(past_progress(run), [f"updated: {CANDIDATE} -> {NEXT} (bundled)",
                                              "probed: staged", "retired: removed"],
                         described(run))
        self.assertIsNone(run.handed_over)

        self.assert_updated(root, before)
        self.assertEqual(len(self.feed.requests), asked, "the offline update asked the feed")
        self.assertEqual(file_digest(self.next_file), self.next_file_digest,
                         "the next release's launcher file changed")


def report_times(case: str, run: Run) -> None:
    """Prints how long `run`, the run of `case`, took from its start to its update's report, and
    from the old copy's exit to the new copy's sweep; and a `flag:` line when the latter passed
    HAND_OVER_FLAG_SECONDS, which a slow system may, without failing the case."""
    updated = first_line(run.out, lambda text: text.startswith("updated: "))
    swept = first_line(run.out, lambda text: SWEPT.fullmatch(text) is not None)
    to_update = updated.at - run.started
    hand_over = swept.at - run.exited
    print(f"{case}: updated {to_update:.2f} s after the start; the new copy swept "
          f"{hand_over:.2f} s after the old one exited", file=sys.stderr)
    if hand_over > HAND_OVER_FLAG_SECONDS:
        print(f"flag: {case}: the hand-over took {hand_over:.2f} s, more than "
              f"{HAND_OVER_FLAG_SECONDS} s", file=sys.stderr)


def first_line(lines: Sequence[Line], wanted) -> Line:
    """The first of `lines` whose text `wanted` takes."""
    return next(line for line in lines if wanted(line.text))


if __name__ == "__main__":
    unittest.main()
