from __future__ import annotations

import hashlib
from pathlib import Path
import re
import shutil
import sys
from typing import Callable, List, NamedTuple, Tuple
from urllib.parse import quote
import urllib.request
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import linux_notices

SOURCE_FILES = "https://launchpad.net/ubuntu/+archive/primary/+sourcefiles"
PACKAGE_TABLE = f"{linux_notices.NOTICE_FOLDER}/{linux_notices.PACKAGE_TABLE}"
CHANGES = "CHANGES.txt"
CHANGES_TEXT = (
    "The Gauntlet Dark Legacy launcher's Linux window bundle carries Ubuntu 24.04's binary "
    "packages built from these source packages, which packages.txt lists by binary package and "
    "version. It changes the binaries in two ways only: each ELF file's RUNPATH is set to the "
    "bundle's library folder relative to the file ($ORIGIN), and libwebkit2gtk-4.1.so.0's three "
    "copies of the library folder name /usr/lib/x86_64-linux-gnu are replaced by "
    "././/lib/x86_64-linux-gnu, which names the same folder relative to the bundle's usr folder.\n")
DSC_SECTION = "Checksums-Sha256:"
DSC_FILE = re.compile(r" ([0-9a-f]{64}) ([0-9]+) ([A-Za-z0-9][A-Za-z0-9.+~_-]*)")
FETCH_TIMEOUT = 300
BLOCK = 1 << 20
USER_AGENT = "gdl-release-sources"

Fetcher = Callable[[str, Path], None]


class SourcesError(ValueError):
    pass


class SourcePackage(NamedTuple):
    name: str
    version: str

    @property
    def unversioned(self) -> str:
        return self.version.split(":", 1)[-1]

    @property
    def folder(self) -> str:
        return f"{self.name}_{self.unversioned}"

    @property
    def dsc(self) -> str:
        return f"{self.folder}.dsc"

    def url(self, file: str) -> str:
        return f"{SOURCE_FILES}/{quote(self.name)}/{quote(self.version)}/{quote(file)}"


def source_packages(table: str) -> List[SourcePackage]:
    found = set()
    for number, line in enumerate(table.splitlines(), 1):
        fields = line.split(linux_notices.FIELD_SEPARATOR)
        if len(fields) != 5 or not fields[2] or not fields[3]:
            raise SourcesError(f"packages.txt line {number} is not five fields with a source")
        found.add(SourcePackage(fields[2], fields[3]))
    if not found:
        raise SourcesError("packages.txt names no package")
    return sorted(found)


def dsc_files(text: str) -> List[Tuple[str, str, int]]:
    files = []
    inside = False
    for line in text.splitlines():
        if line == DSC_SECTION:
            inside = True
            continue
        if inside and line.startswith(" "):
            matched = DSC_FILE.fullmatch(line)
            if matched is None:
                raise SourcesError(f"a {DSC_SECTION} line is unreadable: {line!r}")
            files.append((matched.group(3), matched.group(1), int(matched.group(2))))
        else:
            inside = False
    if not files:
        raise SourcesError(f"the source description names no file under {DSC_SECTION}")
    return files


def fetch_url(url: str, target: Path) -> None:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=FETCH_TIMEOUT) as response, \
            open(target, "xb") as written:
        shutil.copyfileobj(response, written, BLOCK)


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(BLOCK), b""):
            digest.update(block)
    return digest.hexdigest()


def gather_package(package: SourcePackage, output: Path, fetch: Fetcher) -> None:
    folder = output / package.folder
    folder.mkdir()
    dsc = folder / package.dsc
    fetch(package.url(package.dsc), dsc)
    for name, sha256, size in dsc_files(dsc.read_text(encoding="utf-8", errors="replace")):
        if Path(name).name != name or name == package.dsc:
            raise SourcesError(f"{package.dsc} names {name!r}")
        target = folder / name
        fetch(package.url(name), target)
        if target.stat().st_size != size or file_sha256(target) != sha256:
            raise SourcesError(f"{package.folder}/{name} differs from what {package.dsc} lists")


def gather_sources(table: str, output: Path, fetch: Fetcher = fetch_url) -> List[SourcePackage]:
    packages = source_packages(table)
    output.mkdir(parents=True)
    for package in packages:
        gather_package(package, output, fetch)
    (output / linux_notices.PACKAGE_TABLE).write_text(table, encoding="utf-8", newline="\n")
    (output / CHANGES).write_text(CHANGES_TEXT, encoding="utf-8", newline="\n")
    return packages


def licences_table(licences: Path) -> str:
    with zipfile.ZipFile(licences) as archive:
        try:
            return archive.read(PACKAGE_TABLE).decode("utf-8")
        except KeyError:
            raise SourcesError(f"{licences.name} carries no {PACKAGE_TABLE}") from None
