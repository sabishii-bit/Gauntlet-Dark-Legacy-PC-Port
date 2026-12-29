"""Build folders as a release configure leaves them, for the tests of the release scripts that
judge whether a folder is configured as a release's: the CMake cache, the build file and a
compiler, with nothing built."""

import os
from pathlib import Path
import sys
from typing import Optional

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "release"))
import release  # noqa: E402


def fake_compiler(folder: Path) -> Path:
    """An empty program in `folder` named as the Windows release preset names its compiler, which a
    PATH holding `folder` finds on this system."""
    folder.mkdir(parents=True, exist_ok=True)
    compiler = folder / ("cl.exe" if os.name == "nt" else "cl")
    compiler.write_bytes(b"")
    compiler.chmod(0o755)
    return compiler


def write_release_cache(binary: Path, compiler: Path, build_file: bool = True,
                        **changes: Optional[str]) -> None:
    """Writes in `binary` the CMake cache the Windows release preset and the release entries leave
    there, on the compiler at `compiler`, with `changes` to its values, a value of None dropping the
    entry; and, with `build_file`, the Ninja build file a configure writes once it succeeds."""
    values = {"CMAKE_EXPORT_COMPILE_COMMANDS:UNINITIALIZED": "ON",
              "CMAKE_BUILD_TYPE:STRING": "RelWithDebInfo",
              "CMAKE_CXX_COMPILER:STRING": compiler.as_posix(),
              "CMAKE_RC_COMPILER:FILEPATH": compiler.as_posix(),
              "VCPKG_TARGET_TRIPLET:STRING": "x64-windows-static",
              "CMAKE_MSVC_RUNTIME_LIBRARY:UNINITIALIZED": "MultiThreaded",
              "GDL_ENABLE_NETPLAY:BOOL": "ON", "GDL_EMBED_DISC_ICON:BOOL": "OFF",
              "GDL_ENABLE_VULKAN_VALIDATION:BOOL": "OFF", "GDL_BUILD_TESTS:BOOL": "ON",
              "GDL_HARDEN_ALL:BOOL": "OFF", "GDL_SANITIZE:BOOL": "OFF",
              "GDL_LEGENDS_AUDIO:BOOL": "ON", "GDL_ASSET_DIR:PATH": "",
              "GDL_UNPACKED_DIR:PATH": "", "GDL_DATA_DIR:PATH": (release.ROOT / "data").as_posix(),
              "GDL_TEST_DISCOVERY_FILTER:STRING": "~[gpu]~[assets]~[unpacked]",
              "GDL_CARGO_HOME:PATH": "C:/elsewhere/cargo-home"}
    for key, value in changes.items():
        name = next(entry for entry in values if entry.split(":")[0] == key)
        if value is None:
            del values[name]
        else:
            values[name] = value
    binary.mkdir(parents=True, exist_ok=True)
    (binary / "CMakeCache.txt").write_text(
        "# This is the CMakeCache file.\n\n//Build type\n"
        + "".join(f"{name}={value}\n" for name, value in values.items()), encoding="utf-8")
    build = binary / release.NINJA_BUILD_FILE
    if build_file:
        build.write_text("# Ninja build file\n", encoding="utf-8")
    elif build.exists():
        build.unlink()

