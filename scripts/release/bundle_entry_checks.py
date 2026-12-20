from __future__ import annotations

from pathlib import Path
import sys
from typing import Callable, Dict, List, Sequence, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import entry_file
import payload
import window_bundle

HOST_CACHES = (
    (window_bundle.PIXBUF_CACHE,
     Path("/usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders.cache")),
    (window_bundle.IM_CACHE, Path("/usr/lib/x86_64-linux-gnu/gtk-3.0/3.0.0/immodules.cache")),
    (window_bundle.COMPILED_SCHEMAS, Path("/usr/share/glib-2.0/schemas/gschemas.compiled")))
BUNDLE_STAGING = "bundle"
BUNDLE_FOLDERS = ("bin", window_bundle.BUNDLE_FOLDER)
Wanted = List[Tuple[str, Dict[str, object]]]


def synthetic_bundle(window: Path, staging: Path,
                     caches: Sequence[Tuple[str, Path]] = HOST_CACHES) -> Path:
    builder = window_bundle.WindowBundleBuilder(staging).add_program(window)
    for bundled, host in caches:
        if host.is_file():
            builder.placed(bundled, host)
        else:
            builder.written(bundled, b"")
    bundle, _ = builder.build()
    return bundle


def bundled_member(headless: Path, window: Path, runtime: Path, folder: Path, member: str,
                   version: str) -> Tuple[Path, Path]:
    staging = folder / BUNDLE_STAGING
    staging.mkdir(parents=True)
    bundle = synthetic_bundle(window, staging)
    launcher = staging / member
    entry_file.assemble_entry_file(headless, bundle, runtime, launcher,
                                   payload.WINDOW_BUNDLE_SECTION)
    entry_file.check_entry_sections(launcher, version, bundle, runtime,
                                    payload.WINDOW_BUNDLE_SECTION)
    return launcher, bundle


def bundled_pass(headless: Path, window: Path, runtime: Path, folder: Path, member: str,
                 version: str, cache: Path, identifier: str,
                 run: Callable[[Path, str, Wanted], None],
                 placed: Callable[[str, Path], Wanted]) -> None:
    launcher, bundle = bundled_member(headless, window, runtime, folder, member, version)
    unpacked = cache.joinpath(identifier, *BUNDLE_FOLDERS, entry_file.file_digest(bundle))
    for number, placement in enumerate(("copy written", "copy reused"), 1):
        run(launcher, f"bundle{number}.log", placed(placement, unpacked))
    if not (unpacked / window_bundle.PROGRAM).is_file():
        raise ValueError(f"the bundle was not unpacked into {unpacked}")
