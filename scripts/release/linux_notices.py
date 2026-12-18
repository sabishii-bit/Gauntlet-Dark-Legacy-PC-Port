from __future__ import annotations

import os
from pathlib import Path
import sys
from typing import Dict, List, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import window_bundle

DOC_ROOT = Path("/usr/share/doc")
COPYRIGHT = "copyright"
NOTICE_FOLDER = "licenses/launcher/linux"
PACKAGE_TABLE = "packages.txt"
NOTICES_STAGING = "linux-notices"
MAX_NOTICE_PART = 1 << 20
FIELD_SEPARATOR = "\t"


class NoticesError(ValueError):
    pass


def notice_parts(text: bytes, limit: int = MAX_NOTICE_PART) -> List[bytes]:
    if len(text) <= limit:
        return [text]
    parts: List[bytes] = []
    current = b""
    for line in text.splitlines(keepends=True):
        if len(line) > limit:
            raise NoticesError(f"a notice line holds {len(line)} bytes, more than {limit}")
        if len(current) + len(line) > limit:
            parts.append(current)
            current = b""
        current += line
    if current:
        parts.append(current)
    return parts


def bundle_notices(sources: Dict[str, Path], staging: Path,
                   packages: Optional[window_bundle.UbuntuPackages] = None,
                   doc_root: Path = DOC_ROOT) -> List[Tuple[Path, str]]:
    packages = packages or window_bundle.UbuntuPackages()
    owners = set()
    refused = []
    for bundled, source in sorted(sources.items()):
        if bundled == window_bundle.PROGRAM:
            continue
        owner = packages.owner(source)
        if owner is None:
            refused.append(f"{source} belongs to no installed package")
        else:
            owners.add(owner)
    folder = staging / NOTICES_STAGING
    folder.mkdir(parents=True, exist_ok=True)
    files: List[Tuple[Path, str]] = []
    rows = []
    for package in sorted(owners):
        record = packages.record(package)
        rows.append(FIELD_SEPARATOR.join(record) + "\n")
        notice = doc_root / package / COPYRIGHT
        if not notice.is_file():
            refused.append(f"{package} has no {notice}")
            continue
        parts = notice_parts(Path(os.path.realpath(notice)).read_bytes())
        names = ([f"{package}.txt"] if len(parts) == 1
                 else [f"{package}.{number}.txt" for number in range(1, len(parts) + 1)])
        for name, part in zip(names, parts):
            written = folder / name
            written.write_bytes(part)
            files.append((written, f"{NOTICE_FOLDER}/{name}"))
    if refused:
        raise NoticesError("The window bundle's notices are incomplete:\n" + "\n".join(refused))
    table = folder / PACKAGE_TABLE
    table.write_text("".join(rows), encoding="utf-8")
    return [(table, f"{NOTICE_FOLDER}/{PACKAGE_TABLE}"), *files]
