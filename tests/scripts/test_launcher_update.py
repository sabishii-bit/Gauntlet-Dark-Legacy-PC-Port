"""The launcher's update rehearsal: the candidate, a test-hooks build of the headless program at
VERSION's version, installs the game from a synthetic disc, and its installations are updated to
the next version, a test-hooks build of the same program a version above it: through a release
feed served from loopback as GitHub serves its releases list and downloads, by the installed copy
and by a downloaded copy outside the installation, and offline from the next version's launcher
file. Each update stages and probes a changed game, as a real release's does; one that leaves the
running launcher behind hands over to the copy it put in place, which waits for the old one to
exit and sweeps the retired copies. An update killed at each pass of each fault point it passes,
and a recovery killed in turn, leaves an installation that the player's next start recovers to
the release it was of or to the one the update brings, byte for byte.

Every runtime, launcher file, release, feed and image is synthetic, written as the release scripts
write them (release.py's make_payload, payload.py's section table) by launcher_fixtures; no game
data is read, and no request leaves the machine.

The programs are those `python scripts/launcher.py rehearsal-build` builds, each in a folder named
by its version: in the folder GDL_LAUNCHER_REHEARSAL names, a path from the repository's root,
which must hold both, since a named folder that does not fails rather than skips; else in
build/launcher/rehearsal. Without either, the cases that run them skip.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import signal
import sys
import tempfile
import threading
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
FAULT_VARIABLE = launcher.FAULT_VARIABLE

# The exit code of a test-hooks build that the fault variable ended at the pass it names.
KILLED = 71

# The release the candidate is of, the one the rehearsal updates it to, and an alpha release the
# feed lists after it, which the launcher passes over.
CANDIDATE = launcher.VERSION_FILE.read_text(encoding="utf-8").strip()
NEXT = launcher.next_rehearsal_version(CANDIDATE)
ALPHA = "4.0.0-alpha.3"

# The headless program's file in each version's folder, and the features a test-hooks build lists.
PROGRAM = launcher.HEADLESS_PROGRAM
FEATURES = "test-hooks"

# The launcher copy at an installation's top, the launcher's state folder there and what it keeps
# once its jobs are done: the receipt, the disc's file list, the launch settings, the lock and an
# empty journal folder.
INSTALLED_COPY = "GauntletDarkLegacy-Launcher" + (".exe" if WINDOWS else "")
STATE_DIR = ".gdl-launcher"
RECEIPT_FILE = "receipt.json"
JOURNAL_DIR = "journal"
LOCK_FILE = "lock"
LAUNCH_SETTINGS = "launch.ini"
KEPT_STATE = sorted(["disc-files.json", JOURNAL_DIR, LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE])

# The update's journal in the journal folder, while an update is unfinished or its cleanup is.
UPDATE_JOURNAL = "update.json"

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

# What begins the line a job tells it waits in a hold with, as a recovery waits for the lock a
# killed launcher held until the system lets it go; and the line it tells the hold's end with.
HOLD_LINE = "hold: "
RESUMED_LINE = "resumed"

# The phases a recovery of an update's journal goes through, in turn: the update's, then the
# sweep of what no journal names.
RECOVERY_PHASES = ["recoverUpdate", "finishCleanup"]

# The fault point a recovery passes as it takes an update back, as the fault variable names it.
ROLLBACK_POINT = "update.rollback"

# What an update killed at a pass of a fault point leaves, by the point and the pass, or by the
# point alone where all of its passes are alike: for each phase the kill may leave the update's
# journal in (None: no journal yet), the release whose launcher copy then stands at the
# installation's top (None: none does), what the player's next start's recovery reports of the
# update, and the release the installation is then of, as it was or as the update leaves it.
# Before the journal a kill leaves only what the recovery sweeps; until every move is made it is
# taken back, the installed launcher copy moved aside included; once the new copy is in place, or
# the receipt, it is finished; once the journal records it committed, it is cleaned up.
KILLS = {
    ("update.stage", None): {None: (CANDIDATE, "nothing", CANDIDATE),
                             "staged": (CANDIDATE, "rolledBack", CANDIDATE)},
    ("update.move", None): {"swapping": (CANDIDATE, "rolledBack", CANDIDATE)},
    ("launcher.replace", 1): {"swapping": (None, "rolledBack", CANDIDATE)},
    ("launcher.replace", 2): {"swapping": (NEXT, "finished", NEXT)},
    ("update.commit", 1): {"swapping": (CANDIDATE, "rolledBack", CANDIDATE)},
    ("update.commit", 2): {"swapping": (NEXT, "finished", NEXT)},
    ("update.commit", 3): {"committed": (NEXT, "cleanedUp", NEXT)},
    ("update.cleanup", None): {"committed": (NEXT, "cleanedUp", NEXT)},
}

# More passes of one point than an update of the rehearsal's makes, past which a run that never
# gets past them fails its case rather than go on.
MOST_PASSES = 64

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


def rehearsal_programs(environment: Mapping[str, str] = os.environ, root: Path = ROOT,
                       built: Path = launcher.REHEARSAL) -> tuple[Path, Path] | None:
    """The candidate and next programs: those in the folder REHEARSAL_VARIABLE names in
    `environment`, a path from `root`, which must hold both; else those in `built`, the folder
    rehearsal-build builds them in; or None where that folder does not hold both."""
    named = REHEARSAL_VARIABLE in environment
    folder = root / environment[REHEARSAL_VARIABLE] if named else built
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
    return launcher.without_variable(dict(os.environ), FAULT_VARIABLE)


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


def held(root: Path) -> dict[str, str | None]:
    """What the installation at `root` holds, as an update's kill and its recovery are judged by:
    every entry outside its state folder, as outside_state gives them, and every entry of the
    state folder, the receipt among them, by its path from `root`, but for the lock, which a job
    holds while it runs and so is never read, and the journal folder while it is empty."""
    entries = outside_state(root)
    state = root / STATE_DIR
    for folder, folders, files in os.walk(state):
        here = Path(folder)
        for name in folders:
            path = here / name
            if path != state / JOURNAL_DIR or os.listdir(path):
                entries[path.relative_to(root).as_posix()] = None
        for name in files:
            path = here / name
            if path != state / LOCK_FILE:
                entries[path.relative_to(root).as_posix()] = file_digest(path)
    return entries


def journal_phase(root: Path) -> str | None:
    """The phase the update's journal in the installation at `root` records, or None when there is
    no such journal."""
    try:
        text = (root / STATE_DIR / JOURNAL_DIR / UPDATE_JOURNAL).read_text(encoding="utf-8")
    except FileNotFoundError:
        return None
    return json.loads(text)["phase"]


def leftovers(root: Path) -> list[str]:
    """The names in the state folder of the installation at `root` that an installation does not
    keep once its jobs are done, in byte order."""
    return sorted(set(os.listdir(root / STATE_DIR)) - set(KEPT_STATE))


def folder_name(text: str) -> str:
    """A folder name that tells `text`, with a `-` for each run of characters a name on Windows may
    not hold, or reads badly in a path."""
    return re.sub(r"[^0-9A-Za-z.]+", "-", text)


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


def moves(old: Mapping[str, bytes], new: Mapping[str, bytes]) -> int:
    """How many files an update from the runtime of files `old` to that of files `new` moves, each
    a pass of update.move: every installed name it replaces or removes, aside into its backup,
    then every name it replaces or adds, into place."""
    changed = {name for name in old.keys() & new.keys() if old[name] != new[name]}
    return len(changed | (old.keys() - new.keys())) + len(changed | (new.keys() - old.keys()))


def past_progress(run: Run) -> list[str]:
    """The lines a run, and the copy it handed over to, wrote, but for those that tell a job's
    progress."""
    return [line.text for line in run.out if not line.text.startswith(PROGRESS_LINES)]


def reported(run: Run) -> list[str]:
    """What a run reported: the lines past its job's progress and the holds it waited in."""
    return [text for text in past_progress(run)
            if not text.startswith(HOLD_LINE) and text != RESUMED_LINE]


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
        with tempfile.TemporaryDirectory() as folder:
            built = Path(folder) / "rehearsal"
            (built / CANDIDATE).mkdir(parents=True)
            (built / CANDIDATE / PROGRAM).write_bytes(b"candidate")
            # A build folder that lacks a program is no build: the rehearsal skips.
            self.assertIsNone(rehearsal_programs({}, Path("unused"), built))
            (built / NEXT).mkdir()
            (built / NEXT / PROGRAM).write_bytes(b"next")
            self.assertEqual(rehearsal_programs({}, Path("unused"), built),
                             (built / CANDIDATE / PROGRAM, built / NEXT / PROGRAM))
            # A named folder is read in its place, whatever the build folder holds.
            with self.assertRaisesRegex(AssertionError, REHEARSAL_VARIABLE):
                rehearsal_programs({REHEARSAL_VARIABLE: "elsewhere"}, Path(folder), built)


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

# A program that writes its own id to the file its argument names, as a whole, and then sleeps a
# minute, past any run's deadline here.
SLEEPING = """\
import os, sys, time
with open(sys.argv[1] + ".part", "w") as file:
    file.write(str(os.getpid()))
os.replace(sys.argv[1] + ".part", sys.argv[1])
time.sleep(60)
"""

# A program that starts a copy of Python sleeping a minute on this program's own streams, writes
# the copy's id to the file its first argument names, then `<its second argument>: <the copy's
# id>`, and exits, leaving the copy holding the streams. Its third argument is the flag that starts
# the copy without a window.
LEAVING_A_SLEEPER = """\
import os, subprocess, sys
child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"],
                         stdin=subprocess.DEVNULL, stdout=sys.stdout, stderr=sys.stderr,
                         creationflags=int(sys.argv[3]))
with open(sys.argv[1] + ".part", "w") as file:
    file.write(str(child.pid))
os.replace(sys.argv[1] + ".part", sys.argv[1])
print(f"{sys.argv[2]}: {child.pid}", flush=True)
"""

# The seconds a run that is to outlive its deadline is given; and how often, in seconds, the file
# its program names a process in is looked for.
SHORT_DEADLINE = 3
ID_POLL = 0.05

# Windows: the rights to wait for a process and to end it, and what a wait for an ended one gives.
SYNCHRONIZE = 0x00100000
PROCESS_TERMINATE = 0x0001
WAIT_OBJECT_0 = 0
ENDED_EXIT_CODE = 1


class HeldProcess:
    """A process held by a handle of this process's own, so that its id names it alone whatever
    later takes the id: waited for, and ended should it outlive its test."""

    def __init__(self, pid: int) -> None:
        if WINDOWS:
            import ctypes
            from ctypes import wintypes

            self._kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
            self._kernel32.OpenProcess.restype = ctypes.c_void_p
            self._kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
            self._kernel32.WaitForSingleObject.restype = wintypes.DWORD
            self._kernel32.WaitForSingleObject.argtypes = [ctypes.c_void_p, wintypes.DWORD]
            self._kernel32.TerminateProcess.argtypes = [ctypes.c_void_p, wintypes.UINT]
            self._kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
            self._handle = self._kernel32.OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, False, pid)
            if not self._handle:
                raise ctypes.WinError(ctypes.get_last_error())
        else:
            self._handle = os.pidfd_open(pid)

    def ended_within(self, seconds: float) -> bool:
        """Whether the process has ended, or ends within `seconds`."""
        if WINDOWS:
            waited = self._kernel32.WaitForSingleObject(self._handle, round(seconds * 1000))
            return waited == WAIT_OBJECT_0
        readable, _, _ = select.select([self._handle], [], [], seconds)
        return bool(readable)

    def close(self) -> None:
        """Ends the process when it still runs, and lets go of it."""
        if not self.ended_within(0):
            if WINDOWS:
                self._kernel32.TerminateProcess(self._handle, ENDED_EXIT_CODE)
            else:
                signal.pidfd_send_signal(self._handle, signal.SIGKILL)
        if WINDOWS:
            self._kernel32.CloseHandle(self._handle)
        else:
            os.close(self._handle)


class RunnerTests(unittest.TestCase):
    """The rehearsal's runner reaps a run only once the copy it handed over to has let go of its
    streams, so that the copy can still find the run by its id; and it ends a run that outlives
    its deadline, with what the run left running on its streams."""

    def ended_past_the_deadline(self, program: str, *arguments: str) -> str:
        """Runs `program`, given the file it names a process in and then `arguments`, under a
        deadline it outlives; checks that the runner fails the run, and that the process the
        program named has ended once the runner is done; and gives the runner's failure."""
        with tempfile.TemporaryDirectory(prefix="gdl runner tests ") as folder:
            named = Path(folder) / "pid"
            failures: list[BaseException] = []

            def run() -> None:
                try:
                    run_launcher([sys.executable, "-c", program, str(named), *arguments],
                                 launcher_environment(), timeout=SHORT_DEADLINE)
                except BaseException as error:  # handed to the test's own thread
                    failures.append(error)

            runner = threading.Thread(target=run, name="runner-test")
            runner.start()
            # Held before the deadline, while the program's process sleeps, so that the id it is
            # waited for by is still its own.
            while not named.is_file() and runner.is_alive():
                time.sleep(ID_POLL)
            if not named.is_file():
                self.fail(f"the program named no process: {failures}")
            held = HeldProcess(int(named.read_text(encoding="utf-8")))
            self.addCleanup(held.close)
            runner.join(SHORT_DEADLINE + 3 * fixtures.END_GRACE)
            self.assertFalse(runner.is_alive(), "the runner did not end")
            self.assertEqual([type(failure) for failure in failures], [AssertionError],
                             failures)
            message = str(failures[0])
            self.assertIn(f"ran past its {SHORT_DEADLINE} s", message)
            self.assertTrue(held.ended_within(fixtures.END_GRACE), message)
            return message

    def test_a_run_past_its_deadline_is_ended(self):
        message = self.ended_past_the_deadline(SLEEPING)
        self.assertNotIn("handing over", message)

    def test_the_copy_a_run_hands_over_to_is_ended_with_it_past_the_deadline(self):
        message = self.ended_past_the_deadline(LEAVING_A_SLEEPER, "handedOver",
                                               str(fixtures.NO_WINDOW))
        self.assertIn("handing over to ", message)

    @unittest.skipIf(WINDOWS, "on Windows the runner ends what a run that has exited started "
                              "only by the id of the copy it says it handed over to")
    def test_what_a_run_leaves_on_its_streams_is_ended_past_the_deadline(self):
        # A process the run started but never named, which joined the run's process group.
        message = self.ended_past_the_deadline(LEAVING_A_SLEEPER, "started", "0")
        self.assertNotIn("handing over", message)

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


@dataclass(frozen=True)
class Installed:
    """An installation the candidate made, which the fault cases copy: its folder, what it holds,
    and what an update of it nothing stops leaves, each as `held` gives it."""
    root: Path
    before: dict[str, str | None]
    after: dict[str, str | None]


class UpdateRehearsalTests(unittest.TestCase):
    """The candidate installs, then updates an installation to the next release from a loopback
    feed and offline, handing over where it replaced the running launcher; an update killed at
    any pass of its fault points, or its recovery killed, is recovered to the release before or
    the one after."""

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
        # The installation the fault cases copy, made by the first that asks for it.
        cls.installed = None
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
        cls.candidate_file_digest = file_digest(cls.candidate_file)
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
    def run_program(cls, program: Path, *arguments: object, fault: str | None = None) -> Run:
        """Runs `program` with `arguments` without a window, as run_launcher runs a launcher;
        killed at the pass `fault` names, `<point>:<pass>`, when one is given."""
        environment = cls.environment if fault is None else {**cls.environment,
                                                             FAULT_VARIABLE: fault}
        return run_launcher([program, *arguments], environment)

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

    def assert_handed_over(self, run: Run, lines: Sequence[str], context: str = "") -> None:
        """Checks that `run`, whose report, the lines past its job's progress, ended with `lines`,
        handed over to a new copy, which waited for it to exit and then swept the retired copies;
        and prints how long the update and the hand-over took, flagging a slow hand-over, under
        the case's name and `context`, what of the case the run is."""
        handed, previous, swept = lines
        self.assertIsNotNone(run.handed_over, described(run))
        self.assertEqual(handed, f"handedOver: {run.handed_over}", described(run))
        self.assertRegex(previous, WAITED, described(run))
        self.assertRegex(swept, SWEPT, described(run))
        case = self.id().rsplit(".", 1)[-1]
        report_times(f"{case} ({context})" if context else case, run)

    def assert_updated_itself(self, run: Run, context: str = "") -> None:
        """Checks that `run`, the installed copy's update of its own installation from the feed,
        updated it to the next release, its changed game staged and probed, and handed over to
        the copy it put in place. On Windows it cannot remove the copy it runs from, and the new
        copy removes it once it exited; Linux removes a running program's file, so the old copy
        removes it itself and the new copy finds none. `context` is what of its case the run is,
        for its times."""
        self.assert_ran(run)
        self.assertEqual(phases(run), RELEASE_PHASES, described(run))
        lines = past_progress(run)
        self.assertEqual(len(lines), 6, described(run))
        updated, probed, retired = lines[:3]
        self.assertEqual(updated, f"updated: {CANDIDATE} -> {NEXT} (feed)")
        # The game changed, so the staged one was probed, and it answered.
        self.assertEqual(probed, "probed: staged")
        self.assert_handed_over(run, lines[3:], context)
        if WINDOWS:
            self.assertRegex(retired, LEFT_RETIRED)
            self.assertEqual(lines[5], "retired: removed 1, kept 0")
        else:
            self.assertEqual(retired, "retired: removed")
            self.assertEqual(lines[5], "retired: removed 0, kept 0")

    def copy_of(self, root: Path, name: str) -> Path:
        """A copy of the installation at `root` as it stands, made in the new folder of the
        rehearsal's folder whose name tells `name`."""
        copy = self.work / folder_name(name)
        shutil.copytree(root, copy, symlinks=True)
        return copy

    def base_installation(self) -> Installed:
        """The installation the candidate makes as a player's first install does, which the fault
        cases copy, with what it holds and what the installed copy's update of it from the feed
        leaves when nothing stops it; made once, by the first case that asks for it."""
        cls = type(self)
        if cls.installed is None:
            root = self.install("base")
            self.assert_installation(root, CANDIDATE, self.candidate_runtime, self.candidate_file)
            reference = self.copy_of(root, "reference")
            run = self.run_program(reference / INSTALLED_COPY, "--update", reference, "--yes",
                                   "--feed", self.feed.base)
            self.assert_updated_itself(run, "the reference update")
            self.assert_updated(reference, outside_state(root))
            cls.installed = Installed(root, held(root), held(reference))
            remove_tree(reference)
        return cls.installed

    def update_killed_at(self, root: Path, fault: str) -> Run:
        """Runs the installed copy of the installation at `root` updating it from the feed, killed
        at the pass `fault` names."""
        return self.run_program(root / INSTALLED_COPY, "--update", root, "--yes", "--feed",
                                self.feed.base, fault=fault)

    def assert_killed(self, run: Run, context: str, told: Sequence[str]) -> None:
        """Checks that `run` was killed at the pass its fault names, as a crash ends a launcher:
        with the fault's exit code, having reported nothing and handed nothing over. The phases it
        told are `told`'s, in turn, but may stop short of where the kill came, since the program
        is ended from its job's thread while lines that thread sent may still wait to be written:
        where the kill came is the journal's to tell."""
        self.assertEqual((run.code, run.stderr), (KILLED, ""), f"{context}: {described(run)}")
        self.assertEqual(reported(run), [], f"{context}: {described(run)}")
        self.assertIsNone(run.handed_over, f"{context}: {described(run)}")
        printed = phases(run)
        self.assertEqual(printed, list(told[:len(printed)]), f"{context}: {described(run)}")

    def killed_copy(self, fault: str, phase: str, context: str) -> Path:
        """A copy of the base installation, in a folder whose name tells `context`, whose installed
        copy's update from the feed was killed at the pass `fault` names, which must leave the
        update's journal in `phase`."""
        root = self.copy_of(self.base_installation().root, context)
        self.assert_killed(self.update_killed_at(root, fault), context, RELEASE_PHASES)
        self.assertEqual(journal_phase(root), phase, context)
        return root

    def launcher_digest(self, release: str) -> str:
        """The SHA-256 of the launcher file of `release`, the candidate's or the next one's, which
        an installation of that release holds as its launcher copy."""
        return self.candidate_file_digest if release == CANDIDATE else self.next_file_digest

    def held_as(self, release: str) -> dict[str, str | None]:
        """What the base installation holds as the release `release`: as the candidate installed
        it, or as the update to the next release leaves it."""
        installed = self.base_installation()
        return installed.before if release == CANDIDATE else installed.after

    def assert_recovered(self, root: Path, context: str, copy: str | None, outcome: str,
                         swept: Sequence[str], release: str) -> None:
        """Recovers the installation at `root`, which a kill left, as the player's next start does,
        and checks what that did. The start is that of the launcher copy at the installation's
        top, which must be of the release `copy`; where `copy` is None, none may stand, and the
        start is that of the next release's launcher file, since a launcher older than the
        installation recovers nothing. The recovery must report `outcome` for the update, having
        swept `swept`, hand nothing over, and leave the installation as the release `release`."""
        installed = root / INSTALLED_COPY
        if copy is None:
            self.assertFalse(installed.exists(), f"{context}: a launcher copy stands")
            program = self.next_file
        else:
            self.assertEqual(file_digest(installed), self.launcher_digest(copy),
                             f"{context}: the launcher copy is not {copy}'s")
            program = installed
        run = self.run_program(program, "--recover", root)
        self.assertEqual((run.code, run.stderr), (0, ""), f"{context}: {described(run)}")
        self.assertEqual(reported(run), ["install: nothing", f"update: {outcome}",
                                         "n64: nothing", "dreamcast: nothing",
                                         *(f"swept: {name}" for name in swept)],
                         f"{context}: {described(run)}")
        self.assertIsNone(run.handed_over, f"{context}: {described(run)}")
        self.assertEqual(held(root), self.held_as(release), f"{context}: not as {release} is")

    def kill_at_every_pass(self, point: str) -> list[str | None]:
        """Kills the installed copy's update of a copy of the base installation from the feed at
        each pass of `point` in turn, each copy recovered as the player's next start recovers it
        to the release KILLS says of the pass, until an update runs past every pass, which must
        update its copy as an update nothing stops does. Gives the phase each kill left the
        update's journal in, in turn, None where it left none."""
        installed = self.base_installation()
        left: list[str | None] = []
        for at in range(1, MOST_PASSES + 1):
            fault = f"{point}:{at}"
            root = self.copy_of(installed.root, fault)
            run = self.update_killed_at(root, fault)
            if run.code == 0:
                self.assert_updated_itself(run, fault)
                self.assertEqual(held(root), installed.after, f"{fault}: not as {NEXT} is")
                remove_tree(root)
                return left
            self.assert_killed(run, fault, RELEASE_PHASES)
            known = KILLS.get((point, at), KILLS.get((point, None)))
            if known is None:
                self.fail(f"{fault}: the update passed {point} more often than it is known to")
            phase = journal_phase(root)
            self.assertIn(phase, known, f"{fault}: the journal is left {phase}")
            copy, outcome, release = known[phase]
            # Without a journal, every name left is the recovery's to sweep: the release's
            # download at least, which comes before the first pass.
            swept = leftovers(root) if phase is None else []
            if phase is None:
                self.assertNotEqual(swept, [], f"{fault}: nothing was left to sweep")
            self.assert_recovered(root, fault, copy, outcome, swept, release)
            left.append(phase)
            remove_tree(root)
        self.fail(f"the update never ran past {MOST_PASSES} passes of {point}")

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
        # over to the copy it put in place.
        run = self.run_program(root / INSTALLED_COPY, "--update", root, "--yes", "--feed",
                               self.feed.base)
        self.assert_updated_itself(run)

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

    def test_every_fault_point_recovers_to_old_or_new(self):
        # Before its journal, what the update fetched and staged is swept; the journal, written
        # last of the staging, has it taken back.
        staging = self.kill_at_every_pass("update.stage")
        self.assertGreater(len(staging), 1, staging)
        self.assertEqual(staging, [None] * (len(staging) - 1) + ["staged"])
        # Each installed file the update replaces or removes moved aside, then each new one put
        # in place, is taken back.
        moved = moves(runtime_files(self.candidate_runtime), runtime_files(self.next_runtime))
        self.assertEqual(self.kill_at_every_pass("update.move"), ["swapping"] * moved)
        # The installed launcher copy moved aside is taken back; the new one in its place has the
        # update finished, by that copy itself, which is never moved.
        self.assertEqual(self.kill_at_every_pass("launcher.replace"), ["swapping"] * 2)
        # The swap recorded is taken back; the receipt written has the update finished; the
        # journal committed, cleaned up.
        self.assertEqual(self.kill_at_every_pass("update.commit"),
                         ["swapping", "swapping", "committed"])
        # Each step of the cleanup is finished by the next start's.
        cleanup = self.kill_at_every_pass("update.cleanup")
        self.assertGreater(len(cleanup), 0)
        self.assertEqual(set(cleanup), {"committed"})

    def test_a_kill_during_recovery_still_recovers(self):
        # Three installed files moved aside, then the next start's recovery killed at each pass of
        # its rollback in turn: the start after it takes back what is left, until a recovery runs
        # past every pass and takes the update back itself.
        first = "update.move:3"
        for at in range(1, MOST_PASSES + 1):
            fault = f"{ROLLBACK_POINT}:{at}"
            context = f"{first}, then {fault}"
            root = self.killed_copy(first, "swapping", context)
            run = self.run_program(root / INSTALLED_COPY, "--recover", root, fault=fault)
            if run.code == 0:
                self.assertEqual((run.stderr, reported(run), run.handed_over),
                                 ("", ["install: nothing", "update: rolledBack",
                                       "n64: nothing", "dreamcast: nothing"], None),
                                 f"{context}: {described(run)}")
                self.assertEqual(held(root), self.held_as(CANDIDATE), f"{context}: not as before")
                remove_tree(root)
                break
            self.assert_killed(run, context, RECOVERY_PHASES)
            # A kill after the rollback's last step, the journal's removal, leaves nothing to do.
            phase = journal_phase(root)
            if phase is not None:
                self.assertEqual(phase, "rollingBack", context)
            outcome = "nothing" if phase is None else "rolledBack"
            self.assert_recovered(root, context, CANDIDATE, outcome, [], CANDIDATE)
            remove_tree(root)
        else:
            self.fail(f"the recovery never ran past {MOST_PASSES} passes of {ROLLBACK_POINT}")
        self.assertGreater(at, 1, "the rollback passed no point")

        # The new launcher copy put in place, then that copy's recovery killed once its journal
        # records the update committed, or once the staging is gone: the start after it cleans up.
        first = "launcher.replace:2"
        for fault in ("update.commit:3", "update.cleanup:1"):
            context = f"{first}, then {fault}"
            root = self.killed_copy(first, "swapping", context)
            run = self.run_program(root / INSTALLED_COPY, "--recover", root, fault=fault)
            self.assert_killed(run, context, RECOVERY_PHASES)
            self.assertEqual(journal_phase(root), "committed", context)
            self.assert_recovered(root, context, NEXT, "cleanedUp", [], NEXT)
            remove_tree(root)


def report_times(case: str, run: Run) -> None:
    """Prints how long `run`, the run of `case`, took from its start to its update's report, and
    from the old copy's exit to the new copy's sweep; and a `flag:` line when the latter passed
    HAND_OVER_FLAG_SECONDS, which a slow system may, without failing the case."""
    updated = first_line(run.out, lambda text: text.startswith("updated: "))
    waited = first_line(run.out, lambda text: WAITED.fullmatch(text) is not None)
    swept = first_line(run.out, lambda text: SWEPT.fullmatch(text) is not None)
    to_update = updated.at - run.started
    # The old copy exited before the new copy said so: an exit noted after that line was noted
    # late, by a thread the system woke after the one that read the line.
    hand_over = swept.at - min(run.exited, waited.at)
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
