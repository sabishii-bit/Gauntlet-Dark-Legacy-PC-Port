from __future__ import annotations

import fnmatch
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Callable, Dict, List, NamedTuple, Optional, Sequence, Set, Tuple
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf_imports

Runner = Callable[[Sequence[str]], str]

OS_RELEASE = Path("/etc/os-release")
BUILD_SYSTEM = (("ID", "ubuntu"), ("VERSION_ID", "24.04"))
MULTIARCH = "x86_64-linux-gnu"
PROGRAM = "usr/bin/gdl-launcher"
LIBRARIES = "usr/lib"
HELPERS = f"usr/lib/{MULTIARCH}/webkit2gtk-4.1"
INJECTED_BUNDLE = "injected-bundle/libwebkit2gtkinjectedbundle.so"
REQUIRED_HELPERS = ("WebKitWebProcess", "WebKitNetworkProcess", INJECTED_BUNDLE)
HELPER_PROGRAMS = ("WebKitWebProcess", "WebKitNetworkProcess", "WebKitGPUProcess")
LEFT_OUT_HELPERS = frozenset({"MiniBrowser"})
PIXBUF_CACHE = "usr/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache"
PIXBUF_LOADERS = frozenset({"libpixbufloader-svg.so"})
IM_MODULES = frozenset({
    "im-am-et.so", "im-broadway.so", "im-cedilla.so", "im-cyrillic-translit.so",
    "im-inuktitut.so", "im-ipa.so", "im-multipress.so", "im-thai.so", "im-ti-er.so",
    "im-ti-et.so", "im-viqr.so", "im-wayland.so", "im-xim.so"})
IM_CACHE = "usr/lib/gtk-3.0/3.0.0/immodules.cache"
SCHEMA_FOLDER = "usr/share/glib-2.0/schemas"
COMPILED_SCHEMAS = f"{SCHEMA_FOLDER}/gschemas.compiled"
SCHEMA_SOURCES = ("*.xml", "*.override")
WEBKIT_LIBRARY = "libwebkit2gtk-4.1.so.0"
WEBKIT_PREFIX = b"/usr/lib/x86_64-linux-gnu"
WEBKIT_RELATIVE_PREFIX = b"././/lib/x86_64-linux-gnu"
WEBKIT_LIBDIR_STRINGS = 3
MANIFEST = "gdl-window.json"
MANIFEST_SCHEMA = 1
WORKING_FOLDER = "usr"
DATA_FOLDER = "usr/share"
BUNDLE_ZIP = "window.zip"
BUNDLE_FOLDER = "window"
ENVIRONMENT = (("GTK_DATA_PREFIX", ""), ("GTK_EXE_PREFIX", "usr"),
               ("GTK_PATH", "usr/lib/gtk-3.0"), ("GTK_IM_MODULE_FILE", IM_CACHE),
               ("GDK_PIXBUF_MODULE_FILE", PIXBUF_CACHE),
               ("GIO_MODULE_DIR", "usr/lib/gio/modules"),
               ("GSETTINGS_SCHEMA_DIR", SCHEMA_FOLDER))
OPTIONAL_ENVIRONMENT = frozenset({"GTK_PATH", "GIO_MODULE_DIR"})
ZIP_TIME = (1980, 1, 1, 0, 0, 0)
ZIP_LEVEL = 9
UNIX_SYSTEM = 3
REGULAR_FILE = 0o100000
PROGRAM_MODE = 0o755
FILE_MODE = 0o644
MAX_FILES = 4096
MAX_FILE_LEN = 512 << 20
MAX_TOTAL_LEN = 1 << 30
MAX_MANIFEST_LEN = 4 << 20
MAX_DEPTH = 12
MAX_COMPONENT = 255
ORIGIN_TOKENS = ("${ORIGIN}", "$ORIGIN")
ORIGIN = "$ORIGIN"
LDCONFIG_ENTRY = re.compile(r"\s*(\S+) \(([^)]*)\) => (.+?)\s*$")
X86_64_FLAG = "x86-64"
MODULE_LINE = re.compile(r'"(?:[^"]*[/\\])?([^"/\\]+\.so)"')
OWNER_LINE = re.compile(r"([a-z0-9][a-z0-9+.-]*)(?::[a-z0-9-]+)?(?:, [^:]+)?: (.+)")
RELEASE_LINE = re.compile(r"\s+release (.*)")
PACKAGE_FILE_LINE = re.compile(r" (-?[0-9]+) (.+?)\s*")
VERSION_LINE = re.compile(r" (?:\*\*\*|   ) (\S+) -?[0-9]+\s*")
VERSION_SOURCE_LINE = re.compile(r" {8}(-?[0-9]+) (.+?)\s*")
UBUNTU_ORIGIN = "Ubuntu"
LOCAL_ORIGIN = "local"
HOST_LIBRARIES = (
    "ld-linux-x86-64.so.2", "libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0",
    "librt.so.1", "libresolv.so.2", "libutil.so.1", "libanl.so.1", "libmvec.so.1",
    "libstdc++.so.6", "libgcc_s.so.1",
    "libGL.so.1", "libGLX.so.0", "libEGL.so.1", "libGLdispatch.so.0", "libOpenGL.so.0",
    "libGLESv2.so.2", "libgbm.so.1", "libdrm*.so.*", "libglapi.so.0", "libvulkan.so.1",
    "libX11.so.6", "libX11-xcb.so.1", "libxcb*.so.*", "libXau.so.6", "libXdmcp.so.6",
    "libXext.so.6", "libXrender.so.1", "libXi.so.6", "libXrandr.so.2", "libXinerama.so.1",
    "libXcursor.so.1", "libXcomposite.so.1", "libXdamage.so.1", "libXfixes.so.3",
    "libXxf86vm.so.1", "libxshmfence.so.1", "libxkbcommon*.so.*", "libwayland-*.so.*",
    "libICE.so.6", "libSM.so.6",
    "libfontconfig.so.1", "libfreetype.so.6", "libharfbuzz.so.0", "libfribidi.so.0",
    "libz.so.1", "libexpat.so.1", "libuuid.so.1", "libgpg-error.so.0", "libcom_err.so.2",
    "libgmp.so.10", "libasound.so.2", "libjack.so.0", "libpipewire-0.3.so.0",
    "libusb-1.0.so.0")


class BundleError(ValueError):
    pass


class SystemLayout(NamedTuple):
    webkit_helpers: Path
    im_modules: Path
    im_query: Path
    pixbuf_query: Path
    schemas: Path
    library_folders: Tuple[Path, ...]


UBUNTU = SystemLayout(
    webkit_helpers=Path(f"/usr/lib/{MULTIARCH}/webkit2gtk-4.1"),
    im_modules=Path(f"/usr/lib/{MULTIARCH}/gtk-3.0/3.0.0/immodules"),
    im_query=Path(f"/usr/lib/{MULTIARCH}/libgtk-3-0t64/gtk-query-immodules-3.0"),
    pixbuf_query=Path(f"/usr/lib/{MULTIARCH}/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders"),
    schemas=Path("/usr/share/glib-2.0/schemas"),
    library_folders=(Path(f"/usr/lib/{MULTIARCH}"), Path(f"/lib/{MULTIARCH}")))


class PackageRecord(NamedTuple):
    package: str
    version: str
    source: str
    source_version: str
    origin: str


def system_output(command: Sequence[str]) -> str:
    return subprocess.run(list(command), check=True, capture_output=True, encoding="utf-8",
                          errors="replace").stdout


def os_release_fields(text: str) -> Dict[str, str]:
    fields = {}
    for line in text.splitlines():
        name, separator, value = line.partition("=")
        if separator and name.strip() and not name.startswith("#"):
            fields[name.strip()] = value.strip().strip('"').strip("'")
    return fields


def require_build_system(os_release: Path = OS_RELEASE) -> None:
    try:
        fields = os_release_fields(os_release.read_text(encoding="utf-8"))
    except OSError as error:
        raise BundleError(f"The window bundle is built on Ubuntu 24.04; {error}") from None
    if any(fields.get(name) != value for name, value in BUILD_SYSTEM):
        raise BundleError("The window bundle is built on Ubuntu 24.04, not on "
                          f"{fields.get('ID', 'an unknown system')} {fields.get('VERSION_ID', '')}"
                          .rstrip())


def is_host_library(soname: str) -> bool:
    return any(fnmatch.fnmatchcase(soname, pattern) for pattern in HOST_LIBRARIES)


def is_elf(path: Path) -> bool:
    with open(path, "rb") as stream:
        return stream.read(len(elf_imports.ELF_MAGIC)) == elf_imports.ELF_MAGIC


def runpath_for(bundled: str) -> str:
    relative = os.path.relpath(LIBRARIES, PurePosixPath(bundled).parent.as_posix())
    relative = relative.replace(os.sep, "/")
    return ORIGIN if relative == "." else f"{ORIGIN}/{relative}"


def expanded(entry: str, origin: Path) -> Path:
    for token in ORIGIN_TOKENS:
        entry = entry.replace(token, str(origin))
    return Path(entry)


def search_folders(found: elf_imports.ElfDynamic, origin: Path) -> List[Path]:
    listed = found.runpath if found.runpath is not None else found.rpath
    return [expanded(entry, origin) for entry in (listed or "").split(":") if entry]


def bare_module_cache(text: str) -> str:
    lines = []
    rewritten = 0
    for line in text.splitlines():
        if line.startswith("#"):
            continue
        module = MODULE_LINE.fullmatch(line.strip())
        if module:
            line = f'"{module.group(1)}"'
            rewritten += 1
        lines.append(line)
    if rewritten == 0:
        raise BundleError("A module cache names no module")
    return "\n".join(lines).strip("\n") + "\n"


def file_digest(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def path_refusal(path: str) -> Optional[str]:
    parts = PurePosixPath(path).parts
    if (not path or path.startswith("/") or "\\" in path or len(parts) > MAX_DEPTH
            or any(part in (".", "..") or len(part.encode("utf-8")) > MAX_COMPONENT
                   for part in parts) or PurePosixPath(path).as_posix() != path):
        return f"{path!r} is no relative bundle path within the limits"
    return None


class UbuntuPackages:
    def __init__(self, run: Runner = system_output) -> None:
        self.run = run
        self.releases: Optional[Dict[str, Dict[str, str]]] = None
        self.records: Dict[str, PackageRecord] = {}

    def owner(self, path: Path) -> Optional[str]:
        for candidate in self.candidates(path):
            try:
                listed = self.run(["dpkg-query", "-S", candidate])
            except subprocess.CalledProcessError:
                continue
            for line in listed.splitlines():
                owned = OWNER_LINE.fullmatch(line.strip())
                if owned and owned.group(2) == candidate:
                    return owned.group(1)
        return None

    @staticmethod
    def candidates(path: Path) -> List[str]:
        names = []
        for name in (path.as_posix(), Path(os.path.realpath(path)).as_posix()):
            for form in (name, alias(name)):
                if form is not None and form not in names:
                    names.append(form)
        return names

    def record(self, package: str) -> PackageRecord:
        if package not in self.records:
            listed = self.run(["dpkg-query", "-W", "-f",
                               "${Version}\t${source:Package}\t${source:Version}\n", package])
            fields = ((listed.splitlines() or [""])[0].split("\t") + ["", "", ""])[:3]
            self.records[package] = PackageRecord(package, *fields,
                                                  self.origin(package, fields[0]))
        return self.records[package]

    def release_table(self) -> Dict[str, Dict[str, str]]:
        if self.releases is None:
            self.releases = {}
            key = None
            for line in self.run(["apt-cache", "policy"]).splitlines():
                release = RELEASE_LINE.fullmatch(line)
                if release and key is not None:
                    self.releases[key] = dict(field.split("=", 1) for field in
                                              release.group(1).split(",") if "=" in field)
                    continue
                source = PACKAGE_FILE_LINE.fullmatch(line)
                key = source.group(2) if source else None
        return self.releases

    def origin(self, package: str, version: str) -> str:
        releases = self.release_table()
        installed = False
        origins = set()
        for line in self.run(["apt-cache", "policy", package]).splitlines():
            listed = VERSION_LINE.fullmatch(line)
            if listed:
                installed = listed.group(1) == version
                continue
            source = VERSION_SOURCE_LINE.fullmatch(line)
            if installed and source:
                origins.add(releases.get(source.group(2), {}).get("o", ""))
        if UBUNTU_ORIGIN in origins:
            return UBUNTU_ORIGIN
        return ",".join(sorted(filter(None, origins))) or LOCAL_ORIGIN


def allowed_modules(folder: Path, names: frozenset) -> List[Path]:
    return sorted(path for path in folder.glob("*.so") if path.name in names)


def alias(name: str) -> Optional[str]:
    if name.startswith("/usr/lib/"):
        return name[len("/usr"):]
    if name.startswith("/lib/"):
        return "/usr" + name
    return None


class WindowBundleBuilder:
    def __init__(self, staging: Path, run: Runner = system_output,
                 layout: SystemLayout = UBUNTU) -> None:
        self.staging = staging
        self.root = staging / BUNDLE_FOLDER
        self.run = run
        self.layout = layout
        self.sources: Dict[str, Path] = {}
        self.generated: Set[str] = set()
        self.programs: Set[str] = set()
        self.root.mkdir(parents=True)

    def placed(self, bundled: str, source: Path, program: bool = False) -> Path:
        if bundled in self.sources or bundled in self.generated:
            raise BundleError(f"{bundled} would be placed twice, from {source} too")
        target = self.root / bundled
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(os.path.realpath(source), target)
        os.chmod(target, PROGRAM_MODE if program else FILE_MODE)
        self.sources[bundled] = source
        if program:
            self.programs.add(bundled)
        return target

    def written(self, bundled: str, data: bytes) -> None:
        if bundled in self.sources or bundled in self.generated:
            raise BundleError(f"{bundled} would be placed twice")
        target = self.root / bundled
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        os.chmod(target, FILE_MODE)
        self.generated.add(bundled)

    def add_program(self, window: Path) -> WindowBundleBuilder:
        self.placed(PROGRAM, window, program=True)
        return self

    def add_webkit_helpers(self) -> WindowBundleBuilder:
        folder = self.layout.webkit_helpers
        missing = [name for name in REQUIRED_HELPERS if not (folder / name).is_file()]
        if missing:
            raise BundleError(f"WebKitGTK's helpers lack {', '.join(missing)} in {folder}")
        for source in sorted(folder.rglob("*")):
            relative = source.relative_to(folder).as_posix()
            if source.is_symlink() or not source.is_file() or relative in LEFT_OUT_HELPERS:
                continue
            self.placed(f"{HELPERS}/{relative}", source, relative in HELPER_PROGRAMS)
        return self

    def add_gtk_modules(self) -> WindowBundleBuilder:
        loaders = Path(self.run(["pkg-config", "--variable=gdk_pixbuf_moduledir",
                                 "gdk-pixbuf-2.0"]).strip())
        self.module_cache(allowed_modules(loaders, PIXBUF_LOADERS), self.layout.pixbuf_query,
                          PIXBUF_CACHE)
        self.module_cache(allowed_modules(self.layout.im_modules, IM_MODULES),
                          self.layout.im_query, IM_CACHE)
        self.add_schemas()
        return self

    def module_cache(self, modules: List[Path], query: Path, cache: str) -> None:
        if not modules:
            raise BundleError(f"No modules to list in {cache}")
        copies = [self.placed(f"{LIBRARIES}/{module.name}", module) for module in modules]
        text = self.run([str(query), *(str(copy) for copy in copies)])
        self.written(cache, bare_module_cache(text).encode("utf-8"))

    def add_schemas(self) -> None:
        with tempfile.TemporaryDirectory(dir=self.staging) as scratch:
            sources = sorted({path for pattern in SCHEMA_SOURCES
                              for path in self.layout.schemas.glob(pattern)})
            if not sources:
                raise BundleError(f"No settings schemas in {self.layout.schemas}")
            for source in sources:
                shutil.copyfile(source, Path(scratch) / source.name)
            self.run(["glib-compile-schemas", "--targetdir", scratch, scratch])
            compiled = Path(scratch) / PurePosixPath(COMPILED_SCHEMAS).name
            if not compiled.is_file():
                raise BundleError("glib-compile-schemas wrote no compiled schemas")
            self.written(COMPILED_SCHEMAS, compiled.read_bytes())

    def library_index(self) -> Dict[str, Path]:
        index: Dict[str, Path] = {}
        for line in self.run(["ldconfig", "-p"]).splitlines():
            entry = LDCONFIG_ENTRY.fullmatch(line)
            if entry and X86_64_FLAG in entry.group(2):
                path = Path(entry.group(3))
                if self.in_library_folder(path):
                    index.setdefault(entry.group(1), path)
        return index

    def in_library_folder(self, path: Path) -> bool:
        return any(path == folder or folder in path.parents
                   for folder in self.layout.library_folders)

    def resolved(self, soname: str, needed_by: Path, found: elf_imports.ElfDynamic,
                 index: Dict[str, Path]) -> Path:
        for folder in search_folders(found, needed_by.parent):
            candidate = folder / soname
            if candidate.is_file():
                if not self.in_library_folder(Path(os.path.normpath(candidate))):
                    raise BundleError(f"{soname}, which {needed_by} needs, lies in {folder}, "
                                      "outside the system's library folders")
                return candidate
        if soname not in index:
            raise BundleError(f"{soname}, which {needed_by} needs, is in no library folder")
        return index[soname]

    def add_libraries(self) -> WindowBundleBuilder:
        index = self.library_index()
        bundled_names = {PurePosixPath(name).name for name in self.sources
                         if PurePosixPath(name).parent.as_posix() == LIBRARIES}
        pending = [name for name in sorted(self.sources) if is_elf(self.root / name)]
        while pending:
            bundled = pending.pop(0)
            found = elf_imports.read_dynamic(self.root / bundled)
            for soname in found.needed:
                if is_host_library(soname) or soname in bundled_names:
                    continue
                source = self.resolved(soname, self.sources[bundled], found, index)
                target = f"{LIBRARIES}/{soname}"
                self.placed(target, source)
                bundled_names.add(soname)
                pending.append(target)
        return self

    def require_ubuntu_sources(self, packages: Optional[UbuntuPackages] = None
                               ) -> WindowBundleBuilder:
        packages = packages or UbuntuPackages(self.run)
        refused = []
        for bundled, source in sorted(self.sources.items()):
            if bundled == PROGRAM:
                continue
            owner = packages.owner(source)
            if owner is None:
                refused.append(f"{source} ({bundled}) belongs to no installed package")
                continue
            origin = packages.record(owner).origin
            if origin != UBUNTU_ORIGIN:
                refused.append(f"{owner}, which holds {source}, comes from {origin}, not Ubuntu")
        if refused:
            raise BundleError("The window bundle takes Ubuntu's own packages only:\n"
                              + "\n".join(refused))
        return self

    def patch(self) -> WindowBundleBuilder:
        for bundled in sorted(self.sources):
            target = self.root / bundled
            if is_elf(target):
                self.run(["patchelf", "--set-rpath", runpath_for(bundled), str(target)])
        webkit = self.root / LIBRARIES / WEBKIT_LIBRARY
        if not webkit.is_file():
            raise BundleError(f"The bundle carries no {WEBKIT_LIBRARY}")
        data = webkit.read_bytes()
        found = data.count(WEBKIT_PREFIX)
        if found != WEBKIT_LIBDIR_STRINGS:
            raise BundleError(f"{WEBKIT_LIBRARY} names {WEBKIT_PREFIX.decode()} {found} times, "
                              f"not {WEBKIT_LIBDIR_STRINGS}")
        webkit.write_bytes(data.replace(WEBKIT_PREFIX, WEBKIT_RELATIVE_PREFIX))
        return self

    def files(self) -> List[str]:
        return sorted(set(self.sources) | self.generated)

    def manifest(self) -> Dict[str, object]:
        names = self.files()
        refusals = list(filter(None, map(path_refusal, names)))
        sizes = {name: (self.root / name).stat().st_size for name in names}
        if len(names) > MAX_FILES:
            refusals.append(f"{len(names)} files, more than {MAX_FILES}")
        refusals += [f"{name} holds {size} bytes, more than {MAX_FILE_LEN}"
                     for name, size in sizes.items() if size > MAX_FILE_LEN]
        if sum(sizes.values()) > MAX_TOTAL_LEN:
            refusals.append(f"{sum(sizes.values())} bytes in all, more than {MAX_TOTAL_LEN}")
        if refusals:
            raise BundleError("The window bundle breaks its limits:\n" + "\n".join(refusals))
        document = {
            "schema": MANIFEST_SCHEMA, "program": PROGRAM, "workingFolder": WORKING_FOLDER,
            "dataFolder": DATA_FOLDER,
            "environment": [{"name": name, "path": path} for name, path in ENVIRONMENT],
            "files": [{"path": name, "size": sizes[name],
                       "sha256": file_digest(self.root / name),
                       "program": name in self.programs} for name in names]}
        data = (json.dumps(document, indent=1) + "\n").encode("utf-8")
        if len(data) > MAX_MANIFEST_LEN:
            raise BundleError(f"The manifest holds {len(data)} bytes, more than {MAX_MANIFEST_LEN}")
        (self.root / MANIFEST).write_bytes(data)
        return document

    def build(self) -> Tuple[Path, Dict[str, Path]]:
        self.manifest()
        output = self.staging / BUNDLE_ZIP
        with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED) as archive:
            for name in sorted([*self.files(), MANIFEST]):
                info = zipfile.ZipInfo(name, ZIP_TIME)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = UNIX_SYSTEM
                mode = PROGRAM_MODE if name in self.programs else FILE_MODE
                info.external_attr = (REGULAR_FILE | mode) << 16
                archive.writestr(info, (self.root / name).read_bytes(), compresslevel=ZIP_LEVEL)
        return output, dict(self.sources)


def build_window_bundle(window: Path, staging: Path, run: Runner = system_output,
                        layout: SystemLayout = UBUNTU) -> Tuple[Path, Dict[str, Path]]:
    return (WindowBundleBuilder(staging, run, layout).add_program(window).add_webkit_helpers()
            .add_gtk_modules().add_libraries().require_ubuntu_sources().patch().build())
