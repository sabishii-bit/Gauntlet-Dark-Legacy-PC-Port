"""Make a launcher file from this source tree: the game built as release.py builds it.
scripts/launcher.py package drives it.

A checkout's commit names the runtime, with -dirty when git sees changes; a tree without git, such
as an unpacked source archive, names it SOURCE_COMMIT, and every file of its data/ folder counts
as tracked, since an archive holds only those. The runtime carries the project's licence, the
game's vcpkg notices and, when cargo-about is installed, the notices of the Rust crates the netplay
transport links. The game builds on the Rust toolchain the launcher's workspace pins, as the
release workflow builds it. The launcher file is written only where none is, or over one this
module wrote, which the checksum line it writes beside each one marks.
"""

import os
from pathlib import Path
import shutil
import subprocess
import sys
from typing import Optional

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # the top-level helpers
import devenv  # noqa: E402
import entry_file  # noqa: E402
import payload  # noqa: E402
import release  # noqa: E402
import setup  # noqa: E402

SOURCE_COMMIT = "source"  # the commit a runtime made from a tree without git names
NAME_PREFIX = "GauntletDarkLegacy"  # the first word of a launcher file's name
CHECKSUM_SUFFIX = ".sha256"  # the checksum line's file, beside the launcher file it names
CHECK_TIMEOUT = 120  # seconds the headless program may take to check the runtime
STAGING_PREFIX = "gdl-package-"
NO_FEATURES = "Features: none"
SECTIONS = {payload.WINDOWS_PLATFORM: (payload.RUNTIME_SECTION,),
            payload.LINUX_PLATFORM: entry_file.ENTRY_SECTIONS}


def git_output(root: Path, *arguments: str) -> Optional[str]:
    """What git prints for `arguments` in `root`, or None when git is missing or refuses, as it does
    in a folder that is no checkout."""
    try:
        completed = subprocess.run(["git", *arguments], cwd=root, capture_output=True,
                                   encoding="utf-8", errors="replace", check=False)
    except OSError:
        return None
    return completed.stdout if completed.returncode == 0 else None


def is_checkout(root: Path) -> bool:
    """Whether `root` is the top of a git checkout, rather than a tree without git, which may lie
    inside another checkout."""
    top = git_output(root, "rev-parse", "--show-toplevel")
    if top is None:
        return False
    try:
        return os.path.samefile(top.strip(), root)
    except OSError:
        return False


def source_commit(root: Path) -> str:
    """The commit a runtime made from `root` names: a checkout's HEAD, with -dirty when git sees
    changes, which never refuse it; SOURCE_COMMIT for a tree without git."""
    if not is_checkout(root):
        return SOURCE_COMMIT
    head = git_output(root, "rev-parse", "HEAD")
    changes = git_output(root, "status", "--porcelain")
    if head is None or changes is None:
        return SOURCE_COMMIT
    return head.strip() + ("-dirty" if changes.strip() else "")


def tracked_data(root: Path) -> set:
    """The data files a runtime made from `root` may carry, by their paths from `root` with forward
    slashes: those git tracks in a checkout, and in a tree without git every file under data/."""
    if is_checkout(root):
        listed = git_output(root, "ls-files", "data")
        if listed is not None:
            return set(listed.splitlines())
    return {path.relative_to(root).as_posix() for path in (root / "data").rglob("*")
            if path.is_file()}


def game_environment() -> dict:
    """The developer environment the game builds in, on the Rust toolchain the launcher's workspace
    pins unless the caller names one: cargo builds the netplay crate from the repository root, where
    rustup would take its own default, which may be too old or unset."""
    env = dict(devenv.environment())
    env.setdefault("RUSTUP_TOOLCHAIN", setup.launcher_toolchain())
    return env


def build_game(system: str, version: str, tests: bool) -> tuple:
    """Builds `system`'s release game in its own folder, configured first unless it is configured as
    a release configures it, so that a repeat build is incremental; with `tests`, the unit tests
    too, which then run. Gives the build folder and the game program, whose --version must be
    `version`."""
    env = game_environment()
    binary = release.build_folder(system)
    if not release.configured(binary):
        devenv.run(release.configure_command(binary), env=env)
    targets = ["gauntlet", *(["tests"] if tests else [])]
    devenv.run(["cmake", "--build", str(binary), "--target", *targets], env=env)
    if tests:
        devenv.run(release.unit_test_command(binary), env=env)
    executable = release.game_executable(binary)
    release.check_game_version(executable, version)
    return binary, executable


def launcher_notices(binary: Path, staging: Path) -> list:
    """The licence notices the runtime carries: the project's licence, the game's vcpkg notices and,
    when cargo-about is installed, those of the Rust crates the netplay transport links."""
    files = release.project_notices(release.ROOT)
    files.extend(release.dependency_notices(binary))
    if shutil.which("cargo-about"):
        files.extend(release.networking_notices(staging))
    else:
        print("cargo-about is not installed: the runtime leaves out the Rust crates' licence notices")
    return files


def make_runtime(binary: Path, executable: Path, staging: Path, version: str, system: str,
                 notices: tuple = ()) -> Path:
    """Writes into `staging` the runtime zip of the game built in `binary`, as a release makes it
    but with the launcher's notices, and gives its path."""
    root = release.ROOT
    files = release.public_game_files(binary, executable, staging, tracked_data(root))
    files.extend(launcher_notices(binary, staging))
    files.extend(notices)
    files.extend(release.compiler_runtime_files())
    if notices:
        files.extend(release.linux_notices.common_licence_texts(files))
    files.extend(release.release_markers(staging))
    runtime = staging / payload.RUNTIME_SECTION
    release.make_payload(runtime, files, version, source_commit(root), system, executable.name)
    return runtime


def output_name(version: str, system: str) -> str:
    """The launcher file's name for `version` on `system`."""
    return f"{NAME_PREFIX}-{version}-{system}" + (".exe" if system.startswith("windows") else "")


def checksum_path(output: Path) -> Path:
    """The file beside `output` that holds its checksum line."""
    return output.with_name(output.name + CHECKSUM_SUFFIX)


def checksum_line(path: Path, name: str) -> str:
    """The checksum line of the file at `path` under `name`: its SHA-256 digest, then the name."""
    return f"{release.digest(path)}  {name}\n"


def made_here(output: Path) -> bool:
    """Whether `output` is a launcher file this module wrote and nothing has changed since: the
    checksum line beside it names it and its digest."""
    try:
        written = checksum_path(output).read_text(encoding="ascii")
    except (OSError, UnicodeError):
        return False
    return written == checksum_line(output, output.name)


def claim(output: Path) -> None:
    """Refuses an existing `output` that this module did not write, which a new one would replace."""
    if os.path.lexists(output) and (output.is_symlink() or not output.is_file()
                                    or not made_here(output)):
        raise ValueError(f"{output} exists and is not a launcher file this command made, or was "
                         "changed since; move it elsewhere to make a new one")


def sections_for(system: str, bundled: bool) -> tuple:
    if bundled and system == payload.LINUX_PLATFORM:
        return entry_file.BUNDLED_SECTIONS
    return SECTIONS[system]


def assemble(system: str, window: Path, headless: Path, runtime: Path, output: Path,
             bundled: bool = False) -> None:
    sections = sections_for(system, bundled)
    if sections in (entry_file.ENTRY_SECTIONS, entry_file.BUNDLED_SECTIONS):
        entry_file.assemble_entry_file(headless, window, runtime, output, sections[0])
        return
    host = headless if payload.WINDOW_SECTION in sections else window
    parts = [(name, window if name == payload.WINDOW_SECTION else runtime) for name in sections]
    payload.append_sections(host, output, parts)


def check_sections(path: Path, version: str, system: str, bundled: bool = False) -> None:
    """Reads the launcher file at `path` back as the launcher reads it, every section's digest
    checked, and refuses it unless it carries the sections SECTIONS names for `system`, in that
    order, and its runtime is of `version` for `system`."""
    found = payload.read_sections(path, verify=True)
    names = [section.name for section in found.sections]
    expected = list(sections_for(system, bundled))
    if names != expected:
        raise ValueError(f"{path} carries the sections {names}, not {expected}")
    record = payload.runtime_build_info(path)
    if (record.get("version"), record.get("platform")) != (version, system):
        raise ValueError(f"{path} carries the runtime of {record.get('version')} for "
                         f"{record.get('platform')}, not of {version} for {system}")


def check_twin(headless: Path, runtime: Path, staging: Path, expected: str) -> str:
    """Packs `runtime` into a copy of the headless program in `staging`, which its --check-payload
    checks as the window program checks its own, and gives the line the check reports, refusing any
    other than `expected`, and a program that reports an optional feature. The copy goes with
    `staging`."""
    twin = staging / headless.name
    payload.append_sections(headless, twin, [(payload.RUNTIME_SECTION, runtime)])
    if os.name != "nt":
        os.chmod(twin, payload.LAUNCHER_MODE)
    completed = subprocess.run([str(twin), "--check-payload"], capture_output=True,
                               encoding="utf-8", errors="replace", timeout=CHECK_TIMEOUT,
                               check=False)
    reported = completed.stdout.splitlines()[:2]
    if completed.returncode != 0 or reported[:1] != [expected]:
        detail = (completed.stderr or completed.stdout).strip()
        raise ValueError(f"the headless program refuses the runtime (exit code "
                         f"{completed.returncode}): {detail}")
    if reported[1:] != [NO_FEATURES]:
        raise ValueError(f"the headless program reports {reported[1:] or 'no features line'}, "
                         f"not {NO_FEATURES!r}")
    return expected


def publish(staged: Path, output: Path) -> None:
    """Puts `staged` in `output`'s place, once `output` is still none or one this module wrote, and
    writes the checksum line that marks it as this module's beside it."""
    claim(output)
    staged_checksum = staged.with_name(checksum_path(output).name)
    staged_checksum.write_text(checksum_line(staged, output.name), encoding="ascii")
    os.replace(staged, output)
    os.replace(staged_checksum, checksum_path(output))


def make_launcher_file(binary: Path, executable: Path, program: Path, headless: Path,
                       output: Path, version: str, system: str, bundled: bool = False) -> str:
    output.parent.mkdir(parents=True, exist_ok=True)
    with payload.temporary_directory(output.parent, STAGING_PREFIX) as staging:
        notices: tuple = ()
        if bundled:
            release.window_bundle.require_build_system()
            program, sources = release.window_bundle.build_window_bundle(program, staging)
            release.bundle_audit.require_window_bundle(program)
            notices = tuple(release.linux_notices.bundle_notices(sources, staging))
        runtime = make_runtime(binary, executable, staging, version, system, notices)
        staged = staging / output.name
        assemble(system, program, headless, runtime, staged, bundled=bundled)
        check_sections(staged, version, system, bundled=bundled)
        verified = check_twin(headless, runtime, staging, f"Verified {version} ({system})")
        publish(staged, output)
    return verified
