#!/usr/bin/env python3
"""Build and test expansion audio with the optional MusyX backend disabled.

    python scripts/checks/expansion_audio.py
    python scripts/checks/expansion_audio.py --preset windows-ninja-release

Uses a separate build/expansion-audio-off cache, never the ordinary game cache.
An already installed dependency tree for the selected preset is reused without
running vcpkg against it. The smoke test needs neither native assets nor a GUI.
"""

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import build
import devenv
import isolated_tree_builder


def commands(root: pathlib.Path, configure_preset: str, jobs: int) -> list[list[str]]:
    if jobs < 1 or jobs > 4:
        raise ValueError("jobs must be between 1 and 4")
    isolated = root / "build" / "expansion-audio-off"
    configure = isolated_tree_builder.configure_command(
        root, configure_preset, configure_preset, isolated,
        ("-DGDL_LEGENDS_AUDIO=OFF", "-DGDL_ENABLE_NETPLAY=OFF", "-DGDL_EMBED_DISC_ICON=OFF"))
    return [configure,
            ["cmake", "--build", str(isolated), "--target", "expansion_audio_tests",
             "--parallel", str(jobs)],
            ["ctest", "--test-dir", str(isolated), "-R", "^expansion_audio_smoke$",
             "--no-tests=error", "--output-on-failure"]]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    presets = build.build_presets()
    ninja = {name: configured for name, configured in presets.items()
             if "-ninja-" in name or "-clang-" in name}
    parser.add_argument("--preset", choices=sorted(ninja), default=devenv.default_preset(),
                        help="ordinary Ninja build preset (default: %(default)s)")
    parser.add_argument("--jobs", type=int, choices=range(1, 5), default=4)
    args = parser.parse_args(argv)
    try:
        planned = commands(devenv.ROOT, ninja[args.preset], args.jobs)
    except ValueError as error:
        parser.error(str(error))
    for command in planned:
        devenv.run(command)
    return 0


if __name__ == "__main__":
    sys.exit(main())
