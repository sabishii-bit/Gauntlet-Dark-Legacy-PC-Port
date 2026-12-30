#!/usr/bin/env python3
import argparse
import pathlib
import subprocess
import sys
from typing import Optional

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import build
import devenv
import isolated_tree_builder

ORDINARY_PRESETS = {"linux-sanitize": "linux-ninja-debug",
                    "windows-sanitize": "windows-ninja-release"}
HARDENED_FOLDERS = ("src/engine/io/checked", "src/engine/addons/lane",
                    "src/engine/addons/package")
RUN_TIME_LIMIT_SECONDS = 400
REPORT_SETTINGS = {"ASAN_OPTIONS": "handle_abort=1:detect_stack_use_after_return=1",
                   "UBSAN_OPTIONS": "print_stacktrace=1"}


def default_preset() -> str:
    return "windows-sanitize" if devenv.WINDOWS else "linux-sanitize"


def commands(root: pathlib.Path, preset: str, jobs: int) -> list[list[str]]:
    isolated = root / "build" / preset
    return [isolated_tree_builder.configure_command(root, preset, ORDINARY_PRESETS[preset], isolated),
            ["cmake", "--build", str(isolated), "--target", "addonreadertests",
             "--parallel", str(jobs)],
            [str(isolated / "bin" / f"addonreadertests{build.EXE}")]]


def run_environment(mutants: Optional[int], seed: Optional[int]) -> dict[str, str]:
    mutation = {"GDL_ADDON_MUTANTS": mutants, "GDL_ADDON_SEED": seed}
    inherited = {name: value for name, value in devenv.environment().items()
                 if name not in mutation}
    asked = {name: str(value) for name, value in mutation.items() if value is not None}
    return {**inherited, **REPORT_SETTINGS, **asked}


def git_output(*arguments: str) -> str:
    return subprocess.run(["git", *arguments], cwd=devenv.ROOT, capture_output=True, text=True,
                          check=True).stdout


def report_due() -> int:
    try:
        tag = git_output("describe", "--tags", "--abbrev=0").strip()
        changed = [folder for folder in HARDENED_FOLDERS
                   if git_output("diff", "--name-only", tag, "HEAD", "--", folder)]
    except (OSError, subprocess.CalledProcessError) as error:
        reason = (getattr(error, "stderr", None) or str(error)).strip()
        print(f"Cannot tell what changed since the last tag: {reason}", file=sys.stderr)
        return 1
    if changed:
        print(f"due=true (changed since {tag}: {', '.join(changed)})")
    else:
        print(f"due=false (no hardened folder changed since {tag})")
    return 0


def positive(text: str) -> int:
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError(f"needs a number above 0, not {value}")
    return value


def run_time_limit(mutants: Optional[int], asked: Optional[int]) -> Optional[int]:
    if asked is not None:
        return asked
    return RUN_TIME_LIMIT_SECONDS if mutants is None else None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Build and run the add-on readers' tests alone under the sanitisers.")
    parser.add_argument("--preset", choices=sorted(ORDINARY_PRESETS), default=default_preset(),
                        help="sanitiser preset (default: %(default)s)")
    parser.add_argument("--jobs", type=int, choices=range(1, 5), default=4)
    parser.add_argument("--mutants", type=positive, metavar="N",
                        help="mutants a seed for the mutation cases, in place of their own number")
    parser.add_argument("--seed", type=positive, metavar="N",
                        help="a number the mutation cases mix into their own seeds")
    parser.add_argument("--time-limit", type=positive, metavar="SECONDS",
                        help=f"longest run of the tests (default: {RUN_TIME_LIMIT_SECONDS}, and "
                             "none with --mutants)")
    parser.add_argument("--due", action="store_true",
                        help="build nothing; print whether a hardened folder changed since the last tag")
    args = parser.parse_args(argv)
    if args.due:
        return report_due()
    try:
        configure, compile_program, program = commands(devenv.ROOT, args.preset, args.jobs)
    except ValueError as error:
        parser.error(str(error))
    devenv.run(configure)
    devenv.run(compile_program)
    try:
        devenv.run(program, env=run_environment(args.mutants, args.seed),
                   timeout=run_time_limit(args.mutants, args.time_limit))
    except subprocess.TimeoutExpired as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
