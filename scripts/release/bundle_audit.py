from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import stat
import sys
import tempfile
from typing import FrozenSet, List, Set, Tuple
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf_imports
import window_bundle

VERSION_CEILINGS = {"GLIBC": (2, 39), "GLIBCXX": (3, 4, 33), "CXXABI": (1, 3, 15),
                    "GCC": (14, 0, 0)}
BUNDLE_HOST_NEEDED = frozenset({
    "ld-linux-x86-64.so.2", "libEGL.so.1", "libGL.so.1", "libX11-xcb.so.1", "libX11.so.6",
    "libXcomposite.so.1", "libXcursor.so.1", "libXdamage.so.1", "libXext.so.6",
    "libXfixes.so.3", "libXi.so.6", "libXinerama.so.1", "libXrandr.so.2", "libXrender.so.1",
    "libc.so.6", "libcom_err.so.2", "libdrm.so.2", "libexpat.so.1", "libfontconfig.so.1",
    "libfreetype.so.6", "libfribidi.so.0", "libgbm.so.1", "libgcc_s.so.1", "libgpg-error.so.0",
    "libharfbuzz.so.0", "libm.so.6", "libresolv.so.2", "libstdc++.so.6",
    "libwayland-client.so.0", "libwayland-cursor.so.0", "libwayland-egl.so.1",
    "libwayland-server.so.0", "libxcb-render.so.0", "libxcb-shm.so.0", "libxcb.so.1",
    "libxkbcommon.so.0", "libz.so.1"})
WEBKIT_ABSOLUTE_PATHS = frozenset({
    "/usr/bin", "/usr/bin/bwrap", "/usr/bin/xdg-dbus-proxy",
    "/usr/include/gstreamer-1.0/gst/base/gstbitwriter.h", "/usr/lib", "/usr/lib64",
    "/usr/libexec/gstreamer-1.0/gst-install-plugins-helper",
    "/usr/libexec/gstreamer-1.0/gst-plugin-scanner",
    "/usr/libexec/gstreamer-1.0/gst-ptp-helper", "/usr/local/lib", "/usr/local/lib64",
    "/usr/local/share", "/usr/local/share/", "/usr/local/share/hyphen", "/usr/share",
    "/usr/share/", "/usr/share/hyphen", "/usr/share/locale"})
ABSOLUTE_PATH = re.compile(rb"/usr/[A-Za-z0-9_+./-]+")
COMPILER_HEADERS = b"/usr/bin/../"
REQUIRED_FILES = (window_bundle.PROGRAM, f"{window_bundle.HELPERS}/WebKitWebProcess",
                  f"{window_bundle.HELPERS}/WebKitNetworkProcess",
                  f"{window_bundle.HELPERS}/{window_bundle.INJECTED_BUNDLE}",
                  window_bundle.COMPILED_SCHEMAS, window_bundle.PIXBUF_CACHE,
                  window_bundle.IM_CACHE)
FILE_CHOOSER_SCHEMA = b"org.gtk.Settings.FileChooser"
MANIFEST_KEYS = frozenset({"schema", "program", "workingFolder", "dataFolder", "environment",
                           "files"})
ZIP_LINK = 0o120000


class BundleAuditError(ValueError):
    pass


def dotted(version: Tuple[int, ...]) -> str:
    return ".".join(str(part) for part in version)


def expected_runpath(bundled: str) -> str:
    return window_bundle.runpath_for(bundled)


def manifest_findings(manifest: object, names: Set[str]) -> List[str]:
    if not isinstance(manifest, dict) or set(manifest) != MANIFEST_KEYS:
        return ["the manifest's fields are not the schema's"]
    findings = []
    if manifest["schema"] != window_bundle.MANIFEST_SCHEMA:
        findings.append(f"the manifest's schema is {manifest['schema']}")
    files = manifest["files"]
    listed = [entry.get("path") for entry in files]
    if len(set(listed)) != len(listed):
        findings.append("the manifest lists a file twice")
    if set(listed) | {window_bundle.MANIFEST} != names:
        findings.append("the zip's entries are not the manifest's files")
    findings += list(filter(None, map(window_bundle.path_refusal, map(str, listed))))
    if len(files) > window_bundle.MAX_FILES:
        findings.append(f"{len(files)} files, more than {window_bundle.MAX_FILES}")
    total = sum(entry.get("size", 0) for entry in files)
    if total > window_bundle.MAX_TOTAL_LEN:
        findings.append(f"{total} bytes, more than {window_bundle.MAX_TOTAL_LEN}")
    programs = {entry["path"] for entry in files if entry.get("program")}
    if manifest["program"] not in programs:
        findings.append(f"the program {manifest['program']} is not listed as a program")
    for variable in manifest["environment"]:
        path = variable.get("path", "")
        if variable.get("name") not in dict(window_bundle.ENVIRONMENT):
            findings.append(f"the variable {variable.get('name')} is not the bundle's")
        elif path and variable["name"] not in window_bundle.OPTIONAL_ENVIRONMENT and not any(
                name == path or name.startswith(path + "/") for name in listed):
            findings.append(f"{variable['name']} names {path}, which the bundle lacks")
    return findings


def elf_findings(name: str, data: bytes, bundled: Set[str]) -> Tuple[List[str], Set[str]]:
    with tempfile.TemporaryDirectory() as scratch:
        path = Path(scratch) / "object"
        path.write_bytes(data)
        try:
            found = elf_imports.read_dynamic(path)
        except elf_imports.ImportsError as error:
            return [f"{name}: {error}"], set()
    findings = []
    host = set()
    for family, ceiling in VERSION_CEILINGS.items():
        version = found.versions.get(family, ())
        if version > ceiling:
            findings.append(f"{name} needs {family}_{dotted(version)}, above "
                            f"{family}_{dotted(ceiling)}")
    for soname in found.needed:
        if window_bundle.is_host_library(soname):
            host.add(soname)
        elif soname not in bundled:
            findings.append(f"{name} needs {soname}, which is neither bundled nor the host's")
    if found.rpath is not None:
        findings.append(f"{name} has a DT_RPATH")
    if found.runpath != expected_runpath(name):
        findings.append(f"{name}'s DT_RUNPATH is {found.runpath}, not {expected_runpath(name)}")
    return findings, host


def webkit_findings(data: bytes) -> List[str]:
    findings = []
    relative = data.count(window_bundle.WEBKIT_RELATIVE_PREFIX)
    if relative != window_bundle.WEBKIT_LIBDIR_STRINGS:
        findings.append(f"{window_bundle.WEBKIT_LIBRARY} names "
                        f"{window_bundle.WEBKIT_RELATIVE_PREFIX.decode()} {relative} times, not "
                        f"{window_bundle.WEBKIT_LIBDIR_STRINGS}")
    if window_bundle.WEBKIT_PREFIX in data:
        findings.append(f"{window_bundle.WEBKIT_LIBRARY} still names "
                        f"{window_bundle.WEBKIT_PREFIX.decode()}")
    inventory = {match.group(0).decode("ascii") for match in ABSOLUTE_PATH.finditer(data)
                 if not match.group(0).startswith(COMPILER_HEADERS)}
    if inventory != set(WEBKIT_ABSOLUTE_PATHS):
        added = sorted(inventory - WEBKIT_ABSOLUTE_PATHS)
        removed = sorted(WEBKIT_ABSOLUTE_PATHS - inventory)
        findings.append(f"{window_bundle.WEBKIT_LIBRARY}'s absolute paths changed: added "
                        f"{added}, removed {removed}")
    return findings


def bundle_findings(zip_path: Path) -> Tuple[List[str], FrozenSet[str]]:
    findings: List[str] = []
    host: Set[str] = set()
    with zipfile.ZipFile(zip_path) as archive:
        infos = archive.infolist()
        names = {info.filename for info in infos}
        if len(names) != len(infos):
            findings.append("the zip holds an entry twice")
        for info in infos:
            mode = info.external_attr >> 16
            if info.is_dir() or stat.S_IFMT(mode) == ZIP_LINK:
                findings.append(f"{info.filename} is no regular file")
        if window_bundle.MANIFEST not in names:
            return findings + ["the zip holds no manifest"], frozenset()
        manifest = json.loads(archive.read(window_bundle.MANIFEST))
        findings += manifest_findings(manifest, names)
        if findings:
            return findings, frozenset()
        listed = {entry["path"]: entry for entry in manifest["files"]}
        bundled = {PurePosixPath(name).name for name in listed
                   if PurePosixPath(name).parent.as_posix() == window_bundle.LIBRARIES}
        for name in REQUIRED_FILES:
            if name not in listed:
                findings.append(f"the bundle lacks {name}")
        for name, entry in sorted(listed.items()):
            data = archive.read(name)
            if len(data) != entry["size"] or hashlib.sha256(data).hexdigest() != entry["sha256"]:
                findings.append(f"{name} does not hold what the manifest lists")
                continue
            if data[:len(elf_imports.ELF_MAGIC)] == elf_imports.ELF_MAGIC:
                found, needed = elf_findings(name, data, bundled)
                findings += found
                host |= needed
            if name == f"{window_bundle.LIBRARIES}/{window_bundle.WEBKIT_LIBRARY}":
                findings += webkit_findings(data)
            if name == window_bundle.COMPILED_SCHEMAS and FILE_CHOOSER_SCHEMA not in data:
                findings.append("the compiled schemas lack org.gtk.Settings.FileChooser")
    return findings, frozenset(host)


def require_window_bundle(zip_path: Path,
                          host_needed: FrozenSet[str] = BUNDLE_HOST_NEEDED) -> FrozenSet[str]:
    findings, host = bundle_findings(zip_path)
    if not findings and host != host_needed:
        findings.append(f"the bundle needs other host libraries: added "
                        f"{sorted(host - host_needed)}, removed {sorted(host_needed - host)}")
    if findings:
        raise BundleAuditError("The window bundle is refused:\n" + "\n".join(findings))
    return host
