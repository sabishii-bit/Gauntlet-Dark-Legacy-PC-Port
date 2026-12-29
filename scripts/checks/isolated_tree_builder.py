import os
import pathlib
import re

COMPILER_TRAITS = ("COMPILER_ID", "COMPILER_VERSION", "COMPILER_ARG1", "COMPILER_TARGET",
                   "COMPILER_ARCHITECTURE_ID", "COMPILER_FRONTEND_VARIANT", "SIMULATE_ID",
                   "SIMULATE_VERSION")


def read_cache(directory: pathlib.Path) -> dict[str, str]:
    path = directory / "CMakeCache.txt"
    if not path.is_file():
        return {}
    values = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith(("#", "//")) or "=" not in line:
            continue
        key, value = line.split("=", 1)
        if ":" in key:
            values[key.split(":", 1)[0]] = value
    return values


def compiler_identity(directory: pathlib.Path, cache: dict[str, str]) -> tuple[str, ...]:
    version = ".".join(cache.get(f"CMAKE_CACHE_{part}_VERSION", "")
                       for part in ("MAJOR", "MINOR", "PATCH"))
    records = list((directory / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake"))
    if all(version.split(".")):
        records = [path for path in records
                   if path.parent.name == version or path.parent.name.startswith(version + "-")]
    identities = set()
    for record in records:
        text = record.read_text(encoding="utf-8")
        values = {key: quoted or bare
                  for key, quoted, bare in re.findall(
                      r'^set\((CMAKE_CXX_[A-Z0-9_]+)\s+(?:"([^"]*)"|([^()\s]+))\)',
                      text, re.MULTILINE)}
        compiler = pathlib.Path(values.get("CMAKE_CXX_COMPILER", ""))
        if (not compiler.is_absolute() or not values.get("CMAKE_CXX_COMPILER_ID") or
                not values.get("CMAKE_CXX_COMPILER_VERSION")):
            raise ValueError(f"Incomplete detected compiler record: {record}")
        identities.add((os.path.normcase(str(compiler.resolve())),
                        *(values.get("CMAKE_CXX_" + trait, "") for trait in COMPILER_TRAITS)))
    if len(identities) != 1:
        raise ValueError(f"Cannot establish one detected compiler identity in {directory}")
    return identities.pop()


def refuse_other_tree(root: pathlib.Path, ordinary: pathlib.Path, source: dict[str, str],
                      isolated: pathlib.Path, destination: dict[str, str]) -> None:
    for directory, cache in ((ordinary, source), (isolated, destination)):
        if cache and (pathlib.Path(cache.get("CMAKE_HOME_DIRECTORY", "")).resolve() !=
                      root.resolve() or cache.get("CMAKE_GENERATOR") != "Ninja"):
            raise ValueError(f"Not this project's Ninja cache: {directory}")
    if not destination:
        return
    remedy = f"use the preset {isolated} was made with, or delete that folder"
    if not source:
        raise ValueError(f"Configure {ordinary.name} first to validate the existing {isolated}")
    for key in ("CMAKE_BUILD_TYPE", "VCPKG_TARGET_TRIPLET"):
        if destination.get(key) != source.get(key):
            raise ValueError(f"{isolated} has a different {key} than {ordinary.name}; {remedy}")
    if compiler_identity(ordinary, source) != compiler_identity(isolated, destination):
        raise ValueError(f"{isolated} uses a different detected C++ compiler than "
                         f"{ordinary.name}; {remedy}")


def configure_command(root: pathlib.Path, preset: str, ordinary_preset: str,
                      isolated: pathlib.Path, settings: tuple[str, ...] = ()) -> list[str]:
    ordinary = root / "build" / ordinary_preset
    source = read_cache(ordinary)
    refuse_other_tree(root, ordinary, source, isolated, read_cache(isolated))
    configure = ["cmake", "--preset", preset, "-B", str(isolated), *settings,
                 "-DGDL_BUILD_TESTS=ON",
                 f"-DGDL_ASSET_DIR={isolated / 'no-assets'}",
                 f"-DGDL_UNPACKED_DIR={isolated / 'no-unpacked'}"]
    installed = pathlib.Path(source.get("VCPKG_INSTALLED_DIR", str(ordinary / "vcpkg_installed")))
    triplet = source.get("VCPKG_TARGET_TRIPLET", "")
    if (source and triplet and (installed / triplet / "include").is_dir() and
            (installed / "vcpkg/status").is_file()):
        return [*configure, f"-DVCPKG_INSTALLED_DIR={installed}", "-DVCPKG_MANIFEST_INSTALL=OFF"]
    return [*configure, f"-DVCPKG_INSTALLED_DIR={isolated / 'vcpkg_installed'}",
            "-DVCPKG_MANIFEST_INSTALL=ON"]
