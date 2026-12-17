"""Build asset-free installers on the target OS, or verify a release tag.

Maintainer workflow (from a clean, committed checkout):
  python scripts/setup.py --yes --no-build
  python -m venv build/installer-venv
  <venv-python> -m pip install -r scripts/release/installer/requirements.txt
  <venv-python> scripts/release/release.py build

Bump VERSION, add docs/changelog/<VERSION>.md, commit, and push v<VERSION> to
publish a GitHub release. Changelogs start with '# <VERSION>' and contain the
reviewed changes for that release; publication uses them as its notes. A manual
Release workflow run builds downloadable artifacts without publishing a release.
This also applies to manual runs on tags. Published/draft versions cannot be reused;
new versions must increase, and release runs share one concurrency lock.
SemVer prerelease suffixes mark GitHub prereleases by default. An optional
docs/changelog/<VERSION>.release.json with matching "version" and boolean
"prerelease" fields can override GitHub status without changing the build version.
No disc image, native assets, extracted media, saves or personal settings are shipped.
Linux targets x86-64 Ubuntu 24.04+ desktops; Vulkan 1.3 drivers remain prerequisites.
Windows targets x64 Windows 10/11. Installers are unsigned until signing is configured.
The wizard installs a fresh game or updates a receipt-bearing installation in place.
Updates replace only inventoried runtime files, preserving disc data, saves and config.
"""

import argparse
import hashlib
import importlib.metadata
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # the top-level helpers
import devenv
import package
from installer.install import payload_inventory, temporary_directory
from installer.releases import runtime_name
from installer.versions import SEMVER

ROOT = devenv.ROOT
NINJA_BUILD_FILE = "build.ninja"  # the build file the release presets' Ninja generator writes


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


def freezer_environment():
    """Do not harvest unrelated Qt/ICU/SSL DLLs from a developer's tool PATH.

    Qt on Windows uses the OS ICU API; a Poppler/Conda icuuc.dll with versioned
    exports has the same filename but cannot satisfy that ABI. PyInstaller's
    dependency search must see the OS libraries, not those unrelated tool kits.
    """
    environment = dict(os.environ)
    for key in ("PYTHONPATH", "PYTHONHOME", "QT_PLUGIN_PATH", "QML2_IMPORT_PATH"):
        environment.pop(key, None)
    environment["PYTHONNOUSERSITE"] = "1"
    paths = [str(Path(sys.executable).parent), sys.base_prefix]
    if devenv.WINDOWS:
        windows = Path(os.environ["SystemRoot"])
        paths.extend((str(windows / "System32"), str(windows)))
    else:
        paths.extend(("/usr/bin", "/bin"))
        # setup-python's interpreter itself can depend on libpython in this folder.
        environment["LD_LIBRARY_PATH"] = str(Path(sys.base_prefix) / "lib")
    environment["PATH"] = os.pathsep.join(paths)
    return environment


def make_payload(output, files, release_version, commit, system, executable):
    """Archive only explicit runtime files, then validate with the installer's own policy."""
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
    payload_inventory(output)
    return metadata


def upstream_license(staging, project, release_version, name):
    """Obtain a verbatim notice from the dependency's exact source release."""
    repository = {"Qt": "qt/qtbase", "QtForPython": "pyside/pyside-setup"}[project]
    url = f"https://raw.githubusercontent.com/{repository}/v{release_version}/LICENSES/{name}"
    with urllib.request.urlopen(url, timeout=60) as response:
        content = response.read(128 * 1024)
    if len(content) < 80 or len(content) == 128 * 1024 or b"<html" in content.lower():
        raise ValueError(f"Invalid license download: {url}")
    target = staging / f"{project}-{name}"
    target.write_bytes(content)
    return target, f"licenses/installer/{project}/{name}"


def installer_notices(staging):
    files = []
    for name in ("PySide6-Essentials", "shiboken6", "PyInstaller"):
        distribution = importlib.metadata.distribution(name)
        found = [path for path in distribution.files or ()
                 if any(word in str(path).lower() for word in ("license", "copying"))
                 and distribution.locate_file(path).is_file()]
        # Qt for Python's Linux wheels omit these records altogether. Its exact
        # source-release notices below are mandatory on every platform instead.
        if not found and name == "PyInstaller":
            raise ValueError(f"Missing license files for {name}")
        for index, path in enumerate(found):
            files.append((Path(distribution.locate_file(path)),
                          f"licenses/installer/{name}/{index}-{path.name}"))
    qt_version = importlib.metadata.version("PySide6-Essentials")
    if importlib.metadata.version("shiboken6") != qt_version:
        raise ValueError("PySide and Shiboken versions differ")
    for name in ("Apache-2.0.txt", "BSD-3-Clause.txt", "GFDL-1.3-no-invariants-only.txt",
                 "GPL-2.0-only.txt", "GPL-3.0-only.txt", "LGPL-3.0-only.txt",
                 "LicenseRef-Qt-Commercial.txt", "Qt-GPL-exception-1.0.txt"):
        files.append(upstream_license(staging, "QtForPython", qt_version, name))
    for name in ("LGPL-3.0-only.txt", "GPL-3.0-only.txt"):
        files.append(upstream_license(staging, "Qt", qt_version, name))
    return files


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
    files.extend(installer_notices(staging))
    python_notices = [Path(sys.base_prefix) / "LICENSE.txt",
                      Path(f"/usr/share/doc/python{sys.version_info.major}.{sys.version_info.minor}/copyright")]
    python_notice = next((path for path in python_notices if path.is_file()), None)
    if python_notice is None:
        # setup-python's Linux distributions keep the license under the standard library.
        import sysconfig
        python_notice = Path(sysconfig.get_path("stdlib")) / "LICENSE.txt"
    if not python_notice.is_file():
        raise ValueError("Missing Python runtime license")
    files.append((python_notice, "licenses/installer/Python.txt"))
    notice = staging / "THIRD-PARTY.txt"
    notice.write_text(
        "Installer: Qt/PySide6 and Shiboken are used under LGPLv3; PyInstaller uses its "
        "GPL exception for frozen applications. Corresponding notices accompany this build.\n"
        "The installer source and build recipe are scripts/release/installer, "
        "scripts/release/install_game.py and scripts/release/release.py in this release's "
        "source archive. They permit rebuilding "
        "with modified Qt/PySide libraries; no signature or activation check restricts this.\n"
        "Qt sources: https://download.qt.io/official_releases/qt/\n"
        "PySide/Shiboken sources: https://download.qt.io/official_releases/QtForPython/\n"
        "PyInstaller sources: https://github.com/pyinstaller/pyinstaller\n"
        "Game dependencies: see licenses/vcpkg and licenses/rust.txt. Windows release games link the Microsoft "
        "Visual C++ runtime statically; the installer carries its own Python/Qt runtime dependencies. "
        "No Microsoft development tools or harvested system DLLs are included.\n"
        "Linux includes libstdc++/libgcc under GPLv3 plus the GCC Runtime Library Exception; "
        "see licenses/gcc. System graphics, audio and windowing libraries are not bundled.\n"
        "Game assets are supplied solely by the player and remain unchanged.\n", encoding="utf-8")
    files.append((notice, "licenses/THIRD-PARTY.txt"))
    return files


def networking_notices(staging):
    """Generate the linked Rust dependency notices from the locked native-target graph."""
    environment = dict(devenv.environment())
    environment["CARGO_HOME"] = str(ROOT / "build/cargo-home")
    target = "x86_64-pc-windows-msvc" if devenv.WINDOWS else "x86_64-unknown-linux-gnu"
    notice = staging / "rust.txt"
    subprocess.run(["cargo-about", "generate", "--locked", "--fail", "--target", target,
                    "--manifest-path", str(ROOT / "src/engine/net/iroh/Cargo.toml"),
                    str(ROOT / "scripts/release/installer/rust-licenses.hbs"),
                    "--output-file", str(notice)], env=environment, cwd=ROOT, check=True)
    if not notice.is_file() or notice.stat().st_size < 1000:
        raise ValueError("Missing networking dependency notices")
    return [(notice, "licenses/rust.txt")]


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


def build_release(args):
    system = system_name()
    release_version = version()
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT, text=True).strip()
    if dirty and not args.allow_dirty:
        raise ValueError("Release builds require a clean checkout (local testing: --allow-dirty)")
    if dirty:
        commit += "-dirty"
    name = f"GauntletDarkLegacy-{release_version}-{system}-setup"
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    final_name = name + (".exe" if devenv.WINDOWS else ".tar.gz")
    for artifact in (final_name, runtime_name(release_version, system), f"{name}-licenses.zip", f"{name}.sha256"):
        if (output / artifact).exists():
            raise ValueError(f"Release artifact already exists: {output / artifact}")
    binary = build_folder(system)
    devenv.run(configure_command(binary))
    devenv.run(["cmake", "--build", str(binary), "--target", "gauntlet", "tests"])
    devenv.run(unit_test_command(binary))
    executable = game_executable(binary)
    check_game_version(executable, release_version)
    with temporary_directory(ROOT / "build", "gdl-release-") as temporary:
        staging = Path(temporary)
        # Public packages use the checked-in defaults only, never local debug/test data.
        tracked_data = set(subprocess.check_output(
            ["git", "ls-files", "data"], cwd=ROOT, text=True).splitlines())
        files = public_game_files(binary, executable, staging, tracked_data)
        files.extend(licenses(binary, staging))
        files.extend(compiler_runtime_files())
        files.extend(release_markers(staging))
        payload = staging / "runtime.zip"
        make_payload(payload, files, release_version, commit, system, executable.name)
        freezer = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--clean", "--onefile", "--noupx",
                   "--windowed", "--name", name, "--distpath", str(staging / "dist"),
                   "--workpath", str(staging / "work"), "--specpath", str(staging),
                   "--paths", str(ROOT / "scripts/release"),
                   "--add-data", f"{payload}{os.pathsep}.",
                   "--add-data", f"{ROOT / 'scripts/release/installer/strings.json'}{os.pathsep}installer",
                   str(ROOT / "scripts/release/install_game.py")]
        subprocess.run(freezer, cwd=ROOT, env=freezer_environment(), check=True)
        frozen = staging / "dist" / (name + (".exe" if devenv.WINDOWS else ""))
        check_frozen_installer(frozen, staging)
        runtime = output / runtime_name(release_version, system)
        shutil.copyfile(payload, runtime)
        if devenv.WINDOWS:
            shutil.copyfile(frozen, output / final_name)
        else:
            with tarfile.open(output / final_name, "w:gz") as archive:
                archive.add(frozen, arcname=name)
        # Notices can also be read before installing (and without extracting the executable).
        with zipfile.ZipFile(output / f"{name}-licenses.zip", "x", zipfile.ZIP_DEFLATED) as archive:
            for source, relative in files:
                if relative.startswith("licenses/"):
                    archive.write(source, relative)
        artifacts = (output / final_name, output / f"{name}-licenses.zip", runtime)
        (output / f"{name}.sha256").write_text(
            "".join(f"{digest(path)}  {path.name}\n" for path in artifacts), encoding="ascii")
    print(f"Ready: {output / final_name}")


def check_frozen_installer(frozen, staging):
    """Check embedded bytes and native GUI startup, including Linux's desktop plugin."""
    checks = [("payload", [str(frozen), "--check-payload"], None),
              ("wizard", [str(frozen), "--check-wizard"], "offscreen")]
    if not devenv.WINDOWS:
        checks.append(("wizard-x11", ["xvfb-run", "-a", str(frozen), "--check-wizard"], "xcb"))
    for name, command, platform_plugin in checks:
        diagnostic = staging / f"check-{name}.log"
        environment = freezer_environment()
        if platform_plugin:
            environment["QT_QPA_PLATFORM"] = platform_plugin
        try:
            subprocess.run([*command, "--diagnostic-log", str(diagnostic)],
                           env=environment, check=True, timeout=120)
        except subprocess.CalledProcessError as error:
            detail = diagnostic.read_text(encoding="utf-8") if diagnostic.exists() else "No Python traceback"
            raise RuntimeError(f"Frozen installer failed {name}:\n{detail}") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    validate = commands.add_parser("check-tag")
    validate.add_argument("tag")
    commands.add_parser("check-installer-tools", help="validate dependency notices before compiling the game")
    build = commands.add_parser("build")
    build.add_argument("--allow-dirty", action="store_true", help="local QA only; marks receipt dirty")
    build.add_argument("--output", type=Path, default=ROOT / "out/releases")
    args = parser.parse_args()
    if args.command == "check-tag":
        print(validate_tag(args.tag))
    elif args.command == "check-installer-tools":
        (ROOT / "build").mkdir(exist_ok=True)
        with temporary_directory(ROOT / "build", "installer-tools-") as staging:
            print(f"Verified {len(installer_notices(staging))} installer dependency notices")
    else:
        build_release(args)


if __name__ == "__main__":
    main()
