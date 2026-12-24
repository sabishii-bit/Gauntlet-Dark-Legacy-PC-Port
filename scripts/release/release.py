"""Build this platform's launcher release on the target OS, or verify a release tag.

Maintainer workflow (from a clean, committed checkout):
  python scripts/setup.py --yes --no-build --launcher
  cargo install cargo-about --version 0.9.2 --locked --features cli
  python scripts/release/release.py build

build configures, builds and tests the release game and builds the launcher's window and headless
programs in their release profile. It writes to --output the launcher file
(GauntletDarkLegacy-<VERSION>-windows-x64-launcher.exe, or
GauntletDarkLegacy-<VERSION>-linux-x64-launcher.tar.gz holding it), its licences zip
GauntletDarkLegacy-<VERSION>-<platform>-licenses.zip and the checksum list
GauntletDarkLegacy-<VERSION>-<platform>.sha256 naming both; it writes no runtime zip. On Linux the
game's debug information goes to --debug-output, outside the runtime.

Bump VERSION, add docs/changelog/<channel>/<VERSION>.md, commit, and push v<VERSION>
to publish a GitHub release; <channel> is the prerelease's leading letters (alpha,
beta, rc) or stable. Changelogs start with '# <VERSION>' and contain the reviewed
changes for that release; publication uses them as its notes. A manual
Release workflow run builds downloadable artifacts without publishing a release.
This also applies to manual runs on tags. Published/draft versions cannot be reused;
new versions must increase, and release runs share one concurrency lock.
SemVer prerelease suffixes mark GitHub prereleases by default. An optional
docs/changelog/<channel>/<VERSION>.release.json with matching "version" and boolean
"prerelease" fields can override GitHub status without changing the build version.
No disc image, native assets, extracted media, saves or personal settings are shipped.
Linux targets x86-64 systems with glibc 2.39 or newer; Vulkan 1.3 drivers remain prerequisites.
Windows targets x64 Windows 10/11.
The launcher file installs the game from the player's own disc image and updates the
installations it made in place.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # the top-level helpers
import devenv
import elf_imports
import package
import payload
from payload import SEMVER, temporary_directory
import bundle_audit
import linux_notices
import window_bundle

ROOT = devenv.ROOT
NINJA_BUILD_FILE = "build.ninja"  # the build file the release presets' Ninja generator writes
BUILD_TARGETS = ("gauntlet", "tests")
RUST_NOTICE_TEMPLATE = "scripts/release/rust-licenses.hbs"
MIN_RUST_NOTICE_LEN = 1000
MAX_NOTICE_LEN = 1 << 20
LAUNCHER_SOURCE = "src/launcher"
LAUNCHER_FONT_NOTICES = ("OFL-AlmendraSC-Regular.txt", "OFL-MedievalSharp.txt",
                         "NOTICE-AuntJudy.txt")
GENERATED_LAUNCHER_SOURCE = "!! src/launcher/desktop/gen/"
REFUSED_LAUNCHER_IMPORT = re.compile(
    r"(?:(?:vcruntime|msvcp|msvcr|concrt|vccorlib)[^/\\]*|ucrtbased|webview2loader)\.dll",
    re.IGNORECASE)
WINDOW_CHECK_TIMEOUT = 120
WINDOW_CHECK_XDG = "xdg"
XDG_FOLDERS = {"XDG_CACHE_HOME": "cache", "XDG_STATE_HOME": "state", "XDG_DATA_HOME": "data",
               "XDG_CONFIG_HOME": "config"}
LAUNCHER_IDENTIFIER = "io.github.sabishii-bit.gdl-launcher"
THIRD_PARTY = (
    "Launcher: the program this game was installed with is written in Rust with Tauri; its "
    "crates' notices are in licenses/launcher/rust.txt and its fonts' in licenses/launcher/fonts. "
    "On Windows it links the Microsoft C runtime and Microsoft's WebView2 loader statically "
    "(licenses/launcher/webview2.txt) and uses the WebView2 Runtime installed on the system, "
    "which it does not include. On Linux it carries WebKitGTK, GTK and the other libraries its "
    "window needs, Ubuntu 24.04's builds with their library search path set to the launcher's own "
    "folder and WebKitGTK's library folder name made relative; licenses/launcher/linux names each "
    "package and version and holds its notices, and licenses/common-licenses holds the licence "
    "texts those and the GCC notices name under /usr/share/common-licenses. Each library is "
    "loaded dynamically, and a modified build of one can be used by naming it in LD_PRELOAD. "
    "The source of each, Ubuntu's source package of the version "
    "licenses/launcher/linux/packages.txt names, is published at "
    "https://github.com/sabishii-bit/gdl-launcher-linux-sources in the release named after this "
    "launcher's version.\n"
    "Game dependencies: see licenses/vcpkg and licenses/rust.txt. Windows release games link the "
    "Microsoft Visual C++ runtime statically. No Microsoft development tools or harvested system "
    "DLLs are included.\n"
    "Linux includes libstdc++/libgcc under GPLv3 plus the GCC Runtime Library Exception; see "
    "licenses/gcc. System graphics, audio and windowing libraries are not bundled.\n"
    "Game assets are supplied solely by the player and remain unchanged.\n"
    "Source: https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port at the commit "
    "build-info.json names.\n")


def version(root=ROOT):
    value = (root / "VERSION").read_text(encoding="utf-8").strip()
    if not SEMVER.fullmatch(value):
        raise ValueError("VERSION must be a semantic version, e.g. 0.1.0-alpha.1 or 1.0.0")
    return value


def validate_tag(tag, root=ROOT):
    expected = "v" + version(root)
    if tag != expected:
        raise ValueError(f"Tag {tag!r} must equal {expected!r}")
    return expected


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        while block := stream.read(1024 * 1024):
            result.update(block)
    return result.hexdigest()


def public_runtime_files(planned_files, tracked_data):
    """Ship checked-in configuration and reviewed notices, never local game media."""
    notices = {
        f"data/licenses/{name}.txt": f"licenses/{name}.txt"
        for name in ("lz4", "amuse", "fmt", "boost-nowide")
    }
    files = []
    for source, destination in planned_files:
        relative = destination.as_posix()
        if relative.startswith("data/"):
            if relative not in tracked_data:
                continue
            if relative in notices:
                relative = notices[relative]
            elif not relative.endswith(".json"):
                raise ValueError(f"Unexpected public data input: {relative}; review the release allowlist")
        files.append((source, relative))
    return files


def make_payload(output, files, release_version, commit, system, executable):
    names = [name for _, name in files]
    if len(set(name.casefold() for name in names)) != len(names):
        raise ValueError("Duplicate release destination")
    if not SEMVER.fullmatch(release_version):
        raise ValueError("Invalid release version")
    hashes = {name: digest(source) for source, name in files}
    metadata = {"version": release_version, "commit": commit, "platform": system,
                "executable": executable, "files": hashes}
    with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for source, name in sorted(files, key=lambda entry: entry[1]):
            archive.write(source, name)
        archive.writestr("build-info.json", json.dumps(metadata, indent=2) + "\n")
    return metadata


def project_notices(root):
    """Require the license terms and embedded project attribution in every release."""
    files = []
    for name, destination in (("LICENSE", "licenses/project.txt"),):
        source = root / name
        if not source.is_file() or not source.read_text(encoding="utf-8").strip():
            raise ValueError(f"Missing project notice: {name}")
        files.append((source, destination))
    return files


def dependency_notices(binary):
    """Read the configured target's inventory, not a stale neighboring triplet."""
    triplet = str(package.build.cache_path(binary, "VCPKG_TARGET_TRIPLET", Path()))
    if not re.fullmatch(r"[A-Za-z0-9_-]+", triplet):
        raise ValueError(f"Missing or invalid configured vcpkg target triplet: {binary}")
    installed = package.build.cache_path(binary, "VCPKG_INSTALLED_DIR", binary / "vcpkg_installed")
    share = installed / triplet / "share"
    copyrights = sorted(share.glob("*/copyright"))
    if not copyrights:
        raise ValueError(f"Missing vcpkg license inventory: {share}")
    return [(path, f"licenses/vcpkg/{path.parent.name}.txt") for path in copyrights]


def licenses(binary, staging):
    """Carry the installed dependency copyright/license notices, not generated asset data."""
    files = project_notices(ROOT)
    files.extend(dependency_notices(binary))
    files.extend(networking_notices(staging))
    files.extend(launcher_program_notices(staging))
    notice = staging / "THIRD-PARTY.txt"
    notice.write_text(THIRD_PARTY, encoding="utf-8")
    files.append((notice, "licenses/THIRD-PARTY.txt"))
    return files


def require_readable_notices(files):
    for source, name in files:
        if name.startswith("licenses/") and source.stat().st_size > MAX_NOTICE_LEN:
            raise ValueError(f"{name} holds more than the {MAX_NOTICE_LEN} bytes the launcher's "
                             "licence page shows")


def crate_notices(manifest, config, staging, staged_name, destination):
    import launcher_file
    environment = launcher_file.game_environment()
    environment["CARGO_HOME"] = str(ROOT / "build/cargo-home")
    target = "x86_64-pc-windows-msvc" if devenv.WINDOWS else "x86_64-unknown-linux-gnu"
    notice = staging / staged_name
    subprocess.run(["cargo-about", "generate", "--locked", "--fail", "--target", target,
                    "--manifest-path", str(manifest),
                    *(["--config", str(config)] if config is not None else []),
                    str(ROOT / RUST_NOTICE_TEMPLATE),
                    "--output-file", str(notice)], env=environment, cwd=ROOT, check=True)
    if not notice.is_file() or notice.stat().st_size < MIN_RUST_NOTICE_LEN:
        raise ValueError(f"Missing Rust crate notices: {manifest}")
    return [(notice, destination)]


def networking_notices(staging):
    """Generate the linked Rust dependency notices from the locked native-target graph."""
    return crate_notices(ROOT / "src/engine/net/iroh/Cargo.toml", None, staging, "rust.txt",
                         "licenses/rust.txt")


def launcher_program_notices(staging):
    launcher = ROOT / LAUNCHER_SOURCE
    files = crate_notices(launcher / "desktop/Cargo.toml", launcher / "about.toml", staging,
                          "launcher-rust.txt", "licenses/launcher/rust.txt")
    given = [(launcher / "ui/fonts" / name, f"licenses/launcher/fonts/{name}")
             for name in LAUNCHER_FONT_NOTICES]
    if devenv.WINDOWS:
        given.append((launcher / "desktop/licenses/webview2.txt", "licenses/launcher/webview2.txt"))
    for source, _ in given:
        if not source.is_file() or source.stat().st_size == 0:
            raise ValueError(f"Missing launcher notice: {source}")
    return files + given


def system_name() -> str:
    """The release platform this machine builds: x86-64 Windows or Linux, never another."""
    if platform.machine().lower() not in ("amd64", "x86_64") or sys.platform not in ("win32", "linux"):
        raise ValueError("Build on x86-64 Windows or Linux; cross-compilation is not supported")
    return "windows-x64" if devenv.WINDOWS else "linux-x64"


def build_folder(system: str) -> Path:
    """The build folder dedicated to `system`'s release game."""
    return ROOT / "build" / f"release-{system}"


def cache_entries() -> dict:
    """The cache entries a release game is configured with beyond its preset's: netplay on, no
    disc icon, retail inputs or Vulkan validation, the checked-in data, and unit tests that leave
    out the private tiers."""
    entries = {"GDL_ENABLE_NETPLAY": "ON", "GDL_EMBED_DISC_ICON": "OFF",
               "GDL_ENABLE_VULKAN_VALIDATION": "OFF", "GDL_ASSET_DIR": "", "GDL_UNPACKED_DIR": "",
               "GDL_DATA_DIR": str(ROOT / "data"),
               "GDL_TEST_DISCOVERY_FILTER": "~[gpu]~[assets]~[unpacked]"}
    if not devenv.WINDOWS:
        entries["CMAKE_BUILD_RPATH_USE_ORIGIN"] = "ON"
    return entries


def configure_command(binary: Path) -> list:
    """The command that configures `binary` afresh as a release game on the release preset, so
    that an older dynamic-CRT cache keeps none of its toolchain or runtime selections; built
    source artifacts are kept."""
    return ["cmake", "--preset", devenv.release_preset(), "--fresh", "-B", str(binary),
            *(f"-D{name}={value}" for name, value in cache_entries().items())]


def preset_cache_variables(name: str) -> dict:
    """The cache variables configure preset `name` sets, with those of the presets it inherits:
    its own win, then the earlier of its parents, as CMake reads them."""
    presets = {preset["name"]: preset for preset in json.loads(
        (ROOT / "CMakePresets.json").read_text(encoding="utf-8"))["configurePresets"]}
    preset = presets[name]
    parents = preset.get("inherits", [])
    values = {}
    for parent in reversed([parents] if isinstance(parents, str) else parents):
        values.update(preset_cache_variables(parent))
    for variable, value in (preset.get("cacheVariables") or {}).items():
        if isinstance(value, dict):
            value = value.get("value")
        if value is None:
            values.pop(variable, None)
        else:
            values[variable] = str(value)
    return values


def cached_values(binary: Path) -> dict:
    """Every entry of `binary`'s CMake cache by name, its value as written; none when unconfigured."""
    cache = binary / "CMakeCache.txt"
    if not cache.is_file():
        return {}
    return dict(re.findall(r"^([^#/\n][^:\n]*):[A-Z]+=(.*)$", cache.read_text(encoding="utf-8"),
                           re.MULTILINE))


def same_cache_value(found: str, wanted: str) -> bool:
    """Whether a cached value is the one wanted, a path compared as the system compares paths, since
    CMake writes them with forward slashes."""
    if found == wanted:
        return True
    return bool(found and wanted) and (os.path.normcase(os.path.normpath(found))
                                       == os.path.normcase(os.path.normpath(wanted)))


def option_defaults() -> dict:
    """The default of every option the root CMakeLists.txt declares, by name: what a configure
    afresh gives each option the release entries leave alone."""
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    return dict(re.findall(r'\boption\(\s*(GDL_\w+)\s+"[^"]*"\s+(ON|OFF)\s*\)', text))


def current_compilers(found: dict, preset: dict) -> bool:
    """Whether every compiler the cache values `found` name is still installed, and each one the
    preset variables `preset` name by program is still the one the developer environment finds,
    which a compiler update changes."""
    path = devenv.environment().get("PATH")
    for name, value in found.items():
        if name.endswith("_COMPILER") and value and shutil.which(value, path=path) is None:
            return False
    for name, program in preset.items():
        if name.endswith("_COMPILER"):
            wanted = shutil.which(program, path=path)
            if wanted is None or not same_cache_value(found.get(name, ""), wanted):
                return False
    return True


def configured(binary: Path) -> bool:
    """Whether `binary` is configured as configure_command configures it: by a configure that
    succeeded, since CMake writes the Ninja build file only then though it saves the cache of a
    failed one; with every cache variable of the release preset, every release entry and every
    other option at its default; and on compilers the developer environment still finds there."""
    if not (binary / NINJA_BUILD_FILE).is_file():
        return False
    preset = preset_cache_variables(devenv.release_preset())
    wanted = {name: value for name, value in preset.items() if not name.endswith("_COMPILER")}
    wanted.update(option_defaults())
    wanted.update(cache_entries())
    found = cached_values(binary)
    return (all(name in found and same_cache_value(found[name], value)
                for name, value in wanted.items())
            and current_compilers(found, preset))


def unit_test_command(binary: Path) -> list:
    """The command that runs `binary`'s unit tests, without the GPU and the private asset tiers:
    no retail data is on the machine that builds a release."""
    return ["ctest", "--test-dir", str(binary), "-LE", "gpu|assets|unpacked", "--output-on-failure"]


def game_executable(binary: Path) -> Path:
    """The game program a build in `binary` makes."""
    return binary / "bin" / ("gauntlet.exe" if devenv.WINDOWS else "gauntlet")


def check_game_version(executable: Path, expected: str) -> None:
    """Refuses a game program whose --version is not `expected`."""
    reported = subprocess.check_output([str(executable), "--version"], text=True).strip()
    if reported != expected:
        raise ValueError(f"Executable version {reported!r} differs from VERSION")


def public_game_files(binary: Path, executable: Path, staging: Path, tracked_data: set) -> list:
    """The game's runtime files a release ships, by their names in the runtime: the program, its
    libraries and shaders, and the checked-in data `tracked_data` names, never local debug or test
    data. A Windows game must be the static-CRT release build."""
    if devenv.WINDOWS and not package.windows_static_crt(binary):
        raise ValueError("Windows releases require the configured static-CRT release preset")
    plan = package.make_plan(executable, None, ROOT / "data", staging / "unused",
                             static_crt=devenv.WINDOWS)
    return public_runtime_files(plan.files, tracked_data)


def compiler_runtime_files() -> list:
    """The compiler's runtime libraries a Linux game carries, with the GCC notices; none on Windows,
    whose release game links its runtime statically."""
    if devenv.WINDOWS:
        return []
    files = []
    for library in ("libstdc++.so.6", "libgcc_s.so.1"):
        compiler = devenv.environment().get("CXX", "g++")
        path = Path(subprocess.check_output([compiler, f"-print-file-name={library}"], text=True).strip())
        if not path.is_absolute() or not path.is_file():
            raise ValueError(f"Missing compiler runtime: {library}")
        files.append((path.resolve(), f"lib/{library}"))
    notices = sorted(Path("/usr/share/doc").glob("gcc-*-base/copyright"))
    if not notices:
        raise ValueError("Missing GCC runtime license notices")
    files.extend((path, f"licenses/gcc/{path.parent.name}.txt") for path in notices)
    return files


def release_markers(staging: Path) -> list:
    """The runtime's VERSION and the portable flag that keeps config/ and saves/ beside the game."""
    portable = staging / "portable.flag"
    portable.write_text("Use config/ and saves/ beside the game executable.\n", encoding="utf-8")
    return [(ROOT / "VERSION", "VERSION"), (portable, "portable.flag")]


def require_clean_launcher_source():
    listed = subprocess.check_output(["git", "status", "--porcelain", "--ignored=traditional",
                                      "--untracked-files=normal", "--", LAUNCHER_SOURCE],
                                     cwd=ROOT, text=True).splitlines()
    unexpected = [line for line in listed if line != GENERATED_LAUNCHER_SOURCE]
    if unexpected:
        raise ValueError("Release builds require the launcher's source as committed, without "
                         f"other files: {', '.join(unexpected)}")


def build_launcher_programs():
    import launcher
    code = launcher.build_release_programs()
    if code != 0:
        raise RuntimeError(f"The launcher's release build failed with exit code {code}")
    return (launcher.RELEASE_PROGRAMS / launcher.WINDOW_PROGRAM,
            launcher.RELEASE_PROGRAMS / launcher.HEADLESS_PROGRAM)


def stripped_game(executable, staging, debug_name, release_version):
    stripped = staging / "stripped" / executable.name
    stripped.parent.mkdir()
    debug = staging / debug_name
    subprocess.run(["objcopy", "--only-keep-debug", "--compress-debug-sections=zlib",
                    str(executable), str(debug)], check=True)
    subprocess.run(["strip", "--strip-debug", "-o", str(stripped), str(executable)], check=True)
    shutil.copymode(executable, stripped)
    check_game_version(stripped, release_version)
    listing = subprocess.check_output(["readelf", "-S", "-W", str(stripped)], text=True)
    if ".debug_" in listing:
        raise ValueError(f"The stripped game still carries debug sections: {stripped}")
    return stripped, debug


def require_launcher_imports(window):
    refused = [name for name in package.pe_imports(window) if REFUSED_LAUNCHER_IMPORT.fullmatch(name)]
    if refused:
        raise ValueError("The launcher must link the C runtime and the WebView2 loader statically; "
                         f"it imports {', '.join(refused)}")


def linux_runtime_programs(files, executable_name):
    return [source for source, name in files
            if name in (executable_name, "lfdecode") or package.runtime_library(PurePosixPath(name))]


def check_member(member, release_version, system):
    import launcher
    import launcher_file
    expected = [f"Verified {release_version} ({system})", launcher_file.NO_FEATURES]
    completed = launcher.text_busy_retried(lambda: subprocess.run(
        [str(member), "--check-payload"], capture_output=True, encoding="utf-8", errors="replace",
        timeout=launcher_file.CHECK_TIMEOUT, check=False))
    reported = completed.stdout.splitlines()
    if completed.returncode != 0 or reported != expected:
        detail = completed.stderr.strip()
        raise ValueError(f"The launcher file's own check exits {completed.returncode} reporting "
                         f"{reported}, not {expected}" + (f": {detail}" if detail else ""))


def check_release_window(program, staging):
    report = staging / "check-window.log"
    xdg = staging.absolute() / WINDOW_CHECK_XDG
    environment = dict(os.environ)
    for variable, folder in XDG_FOLDERS.items():
        (xdg / folder).mkdir(mode=0o700, parents=True, exist_ok=True)
        environment[variable] = str(xdg / folder)
    entry_log = xdg / XDG_FOLDERS["XDG_STATE_HOME"] / LAUNCHER_IDENTIFIER / "logs" / "entry.log"
    headless_display = (not devenv.WINDOWS and not os.environ.get("DISPLAY")
                        and not os.environ.get("WAYLAND_DISPLAY"))
    display = ["xvfb-run", "-a"] if headless_display else []
    try:
        subprocess.run([*display, str(program), "--check-window", "--diagnostic-log", str(report)],
                       check=True, timeout=WINDOW_CHECK_TIMEOUT, env=environment)
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
        detail = (report.read_text(encoding="utf-8", errors="replace") if report.is_file()
                  else "no window report was written")
        if entry_log.is_file():
            detail += (f"\n{entry_log}:\n"
                       + entry_log.read_text(encoding="utf-8", errors="replace"))
        raise RuntimeError(f"The launcher file failed its window self-check:\n{detail}") from error


def build_release(args):
    import launcher_file
    system = system_name()
    if not devenv.WINDOWS:
        window_bundle.require_build_system()
    release_version = version()
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT, text=True).strip()
    if dirty and not args.allow_dirty:
        raise ValueError("Release builds require a clean checkout (local testing: --allow-dirty)")
    if dirty:
        commit += "-dirty"
    require_clean_launcher_source()
    output = args.output.resolve()
    debug_folder = args.debug_output.resolve()
    if debug_folder == output or output in debug_folder.parents:
        raise ValueError(f"--debug-output must lie outside --output: {debug_folder}")
    launcher_output = output / payload.launcher_asset(release_version, system)
    licences_output = output / payload.licences_asset(release_version, system)
    list_output = output / payload.checksums_asset(release_version, system)
    debug = None if devenv.WINDOWS else debug_folder / f"gauntlet-{release_version}-{system}.debug"
    for artifact in (launcher_output, licences_output, list_output, debug):
        if artifact is not None and os.path.lexists(artifact):
            raise ValueError(f"Release artifact already exists: {artifact}")
    output.mkdir(parents=True, exist_ok=True)
    binary = build_folder(system)
    environment = launcher_file.game_environment()
    devenv.run(configure_command(binary), env=environment)
    devenv.run(["cmake", "--build", str(binary), "--target", *BUILD_TARGETS], env=environment)
    devenv.run(unit_test_command(binary), env=environment)
    executable = game_executable(binary)
    check_game_version(executable, release_version)
    window, headless = build_launcher_programs()
    (ROOT / "build").mkdir(exist_ok=True)
    with temporary_directory(ROOT / "build", "gdl-release-") as temporary:
        staging = Path(temporary)
        # Public packages use the checked-in defaults only, never local debug/test data.
        tracked_data = set(subprocess.check_output(
            ["git", "ls-files", "data"], cwd=ROOT, text=True).splitlines())
        files = public_game_files(binary, executable, staging, tracked_data)
        if debug is not None:
            stripped, staged_debug = stripped_game(executable, staging, debug.name, release_version)
            files = [(stripped if name == executable.name else source, name) for source, name in files]
        files.extend(licenses(binary, staging))
        bundle = None
        if not devenv.WINDOWS:
            bundle, sources = window_bundle.build_window_bundle(window, staging)
            bundle_audit.require_window_bundle(bundle)
            files.extend(linux_notices.bundle_notices(sources, staging))
        files.extend(compiler_runtime_files())
        if not devenv.WINDOWS:
            files.extend(linux_notices.common_licence_texts(files))
        files.extend(release_markers(staging))
        require_readable_notices(files)
        runtime = staging / payload.RUNTIME_SECTION
        make_payload(runtime, files, release_version, commit, system, executable.name)
        launcher_file.check_twin(headless, runtime, staging, f"Verified {release_version} ({system})")
        staged = staging / (launcher_output.name if devenv.WINDOWS
                            else payload.linux_member(release_version))
        bundled = bundle is not None
        launcher_file.assemble(system, bundle or window, headless, runtime, staged, bundled)
        launcher_file.check_sections(staged, release_version, system, bundled)
        carried = {section.name: section.sha256
                   for section in payload.read_sections(staged, verify=False).sections}
        if carried.get(payload.RUNTIME_SECTION) != digest(runtime):
            raise ValueError("The launcher file carries another runtime than the one checked")
        if payload.WINDOW_SECTION in carried and carried[payload.WINDOW_SECTION] != digest(window):
            raise ValueError("The launcher file carries another window program than the one built")
        if bundled and carried.get(payload.WINDOW_BUNDLE_SECTION) != digest(bundle):
            raise ValueError("The launcher file carries another window bundle than the one built")
        if devenv.WINDOWS:
            require_launcher_imports(staged)
        else:
            elf_imports.require_linux_imports(headless, window,
                                              linux_runtime_programs(files, executable.name))
        if os.name != "nt":
            os.chmod(staged, payload.LAUNCHER_MODE)
        if payload.WINDOW_SECTION in carried or payload.WINDOW_BUNDLE_SECTION in carried:
            check_member(staged, release_version, system)
        check_release_window(staged, staging)
        if devenv.WINDOWS:
            with staged.open("rb") as source, launcher_output.open("xb") as target:
                shutil.copyfileobj(source, target)
        else:
            payload.linux_asset(staged, release_version, launcher_output)
        # Notices can also be read before installing (and without extracting the executable).
        with zipfile.ZipFile(licences_output, "x", zipfile.ZIP_DEFLATED) as archive:
            for source, relative in files:
                if relative.startswith("licenses/"):
                    archive.write(source, relative)
        listed = "".join(f"{digest(path)}  {path.name}\n" for path in (launcher_output, licences_output))
        with list_output.open("xb") as stream:
            stream.write(listed.encode("ascii"))
        if debug is not None:
            debug.parent.mkdir(parents=True, exist_ok=True)
            with staged_debug.open("rb") as source, debug.open("xb") as target:
                shutil.copyfileobj(source, target)
    print(f"Ready: {launcher_output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    validate = commands.add_parser("check-tag")
    validate.add_argument("tag")
    commands.add_parser("check-launcher-tools",
                        help="validate the Rust crates' notices before compiling the game")
    build = commands.add_parser("build")
    build.add_argument("--allow-dirty", action="store_true", help="local QA only; marks receipt dirty")
    build.add_argument("--output", type=Path, default=ROOT / "out/releases")
    build.add_argument("--debug-output", type=Path, default=ROOT / "out/debug",
                       help="where a Linux build puts the game's debug information")
    hosts = commands.add_parser("check-linux-hosts",
                                help="start the built Linux launcher on SteamOS-like and bare "
                                     "systems in containers")
    hosts.add_argument("--release-folder", type=Path, default=ROOT / "out/releases")
    hosts.add_argument("--work", type=Path, default=ROOT / "out/linux-hosts")
    sources = commands.add_parser("gather-window-sources",
                                  help="download from Launchpad the Ubuntu source packages of "
                                       "the libraries a Linux release's window bundle carries")
    sources.add_argument("--licences", type=Path, required=True,
                         help="the Linux release's licences zip")
    sources.add_argument("--output", type=Path, required=True, help="a new folder")
    args = parser.parse_args()
    if args.command == "check-tag":
        print(validate_tag(args.tag))
    elif args.command == "check-launcher-tools":
        (ROOT / "build").mkdir(exist_ok=True)
        with temporary_directory(ROOT / "build", "launcher-tools-") as staging:
            notices = networking_notices(staging) + launcher_program_notices(staging)
            require_readable_notices(notices)
            print(f"Verified {len(notices)} launcher dependency notices")
    elif args.command == "check-linux-hosts":
        import linux_hosts
        linux_hosts.check_linux_hosts(args.release_folder.resolve(), version(), args.work.resolve())
    elif args.command == "gather-window-sources":
        import window_sources
        gathered = window_sources.gather_sources(window_sources.licences_table(args.licences),
                                                 args.output)
        print(f"Gathered {len(gathered)} source packages into {args.output}")
    else:
        build_release(args)


if __name__ == "__main__":
    main()
