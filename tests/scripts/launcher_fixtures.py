"""What the launcher's update rehearsal builds and runs, made as the release scripts make it: the
disc it installs from, game runtimes written by release.py's make_payload, launcher files written by
payload.py, the Linux launcher archive, a release feed served from loopback as GitHub serves its
releases list and downloads, and a runner that reads a launcher's output under a deadline and leaves
no copy of it running. Everything here is synthetic: no game data is read or written.
"""

from __future__ import annotations

import ctypes
from dataclasses import dataclass
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import signal
import struct
import subprocess
import sys
import tarfile
import threading
import time
from typing import Callable, Mapping, Sequence
from urllib.parse import quote, unquote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import payload
import process_tree
from release import make_payload

WINDOWS = os.name == "nt"

# The flag that starts a launcher, a console program, without a console window of its own on
# Windows.
NO_WINDOW = subprocess.CREATE_NO_WINDOW if WINDOWS else 0

# The platform this system's launcher and runtime are built for, and the game's executable there.
PLATFORM = "windows-x64" if WINDOWS else "linux-x64"
EXECUTABLE = "gauntlet.exe" if WINDOWS else "gauntlet"

# The vectors the launcher's own tests read too: the icon disc's length and digest.
REHEARSAL_VECTORS = Path(__file__).resolve().parent / "data" / "launcher" / "rehearsal-vectors.json"
VECTORS_SCHEMA = 1

# How long one run of a launcher may take, in seconds, before it and the copy it handed over to
# are ended; and how long the ended run's output is still read for after that.
LAUNCHER_TIMEOUT = 120
END_GRACE = 10

# The line a launcher writes when it has started the installed copy to carry on after it.
HANDED_OVER = re.compile(r"handedOver: (?P<pid>[1-9][0-9]*)")

# The GitHub repository whose releases the launcher reads, and the first word of every asset name.
REPOSITORY = "sabishii-bit/Gauntlet-Dark-Legacy-PC-Port"
ASSET_STEM = "GauntletDarkLegacy"

# Where GitHub serves an alpha release's downloads.
GITHUB_BASE = "https://github.com/"

# What a tag puts before its release's version, and how a download URL writes a version's `+`.
TAG_PREFIX = "v"
ESCAPED_PLUS = "%2B"

# The state of an asset GitHub holds whole, and what its digest of one begins with.
UPLOADED = "uploaded"
DIGEST_PREFIX = "sha256:"

# The platforms every alpha release was built for, and what its assets' names put after the
# version and platform.
ALPHA_PLATFORMS = ("linux-x64", "windows-x64")
ALPHA_SETUPS = {"linux-x64": "-setup.tar.gz", "windows-x64": "-setup.exe"}
ALPHA_LICENCES = "-setup-licenses.zip"
ALPHA_RUNTIME = "-runtime.zip"
ALPHA_LIST = "-setup.sha256"

# How many releases a page of the list holds, as the launcher asks for them.
PAGE_LEN = 100

# What the feed answers its list with, and a download with.
JSON_TYPE = "application/json; charset=utf-8"
OCTET_TYPE = "application/octet-stream"

# The mode of the one file the Linux launcher archive holds: a program anyone may run.
LAUNCHER_MODE = 0o755

# The runtime's files beside the game: its version file, the flag that keeps it portable, the
# settings' defaults, the English text table and the shader a first release ships; the commit the
# runtimes say they were built from.
VERSION_FILE = "VERSION"
PORTABLE_FLAG = "portable.flag"
CONFIG_FILE = "data/config.json"
TEXT_FILE = "data/text/en.json"
OLD_SHADER = "shaders/test.spv"
NEXT_SHADER = "shaders/next.spv"
OLD_SHADER_BYTES = b"shader"
NEXT_SHADER_BYTES = b"next-shader"
EMPTY_TABLE = b"{}"
CHANGED_TEXT = json.dumps({"rehearsal": True}).encode()
COMMIT = "rehearsal"

# The disc the install tests copy, as the launcher's fixtures build it: 16 KiB holding the US
# game's header, a file table of nine rows and three files, the icon an 8x8 RGB5A3 TPL.
ICON_ISO_LEN = 0x4000
GAME_ID = b"GUNE5D"
REVISION_AT, REVISION = 7, 1
GAMECUBE_MARK_AT, GAMECUBE_MARK = 0x1C, bytes([0xC2, 0x33, 0x9F, 0x3D])
FST_EXTENT_AT = 0x424
FST_AT = 0x800
FST_ROW_LEN = 12
FOLDER_KIND = 0x0100_0000
WAR_WAD_AT, WAR_WAD_LEN, WAR_WAD_DATA = 0x1FF0, 32, b"A" * 16
TOWER_WAD_AT, TOWER_WAD_DATA = 0x2800, b"tower"
ICON_DATA_AT, ICON_STAND_IN = 0x2900, b"icon"
# The icon's size: the last word of the file table's ninth row.
ICON_SIZE_FIELD = FST_AT + 8 * FST_ROW_LEN + 8

# The icon's TPL: its magic, one image whose header follows the table's one row, the pixels after
# 64 bytes of header, then a tile of 16 texels at a time, each tile taking the next texel in turn.
TPL_MAGIC = 0x0020_AF30
TPL_HEADER_LEN = 64
TPL_TABLE_AT = 12
TPL_IMAGE_HEADER_AT = 20
RGB5A3 = 5
ICON_SIDE = 8
TILE_SIDE = 4
TILE_TEXELS = 16
TEXELS_IN_TURN = (0xFC00, 0x83E0, 0x3123, 0x0456)

# Windows: the rights a handle needs to ask which job a process runs in.
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


def icon_iso() -> bytes:
    """The disc the launcher's install tests install, byte for byte: the installer tests' disc with
    the icon tests' 8x8 RGB5A3 TPL as its icon. Held to the rehearsal vectors' length and digest,
    which the launcher's own builder is held to too."""
    folders_and_files = [("Gauntlet", True, 0, 7), ("PDATA", True, 1, 4),
                         ("WAR.WAD", False, WAR_WAD_AT, WAR_WAD_LEN), ("WDATA", True, 1, 6),
                         ("TOWER.WAD", False, TOWER_WAD_AT, len(TOWER_WAD_DATA)),
                         ("EMPTY", True, 1, 7), ("carddemo", True, 0, 9),
                         ("icon.tpl", False, ICON_DATA_AT, len(ICON_STAND_IN))]
    table = _file_table(folders_and_files)
    image = bytearray(ICON_ISO_LEN)
    _put(image, 0, GAME_ID)
    _put(image, REVISION_AT, bytes([REVISION]))
    _put(image, GAMECUBE_MARK_AT, GAMECUBE_MARK)
    _put(image, FST_EXTENT_AT, struct.pack(">II", FST_AT, len(table)))
    _put(image, FST_AT, table)
    for at, data in ((WAR_WAD_AT, WAR_WAD_DATA), (TOWER_WAD_AT, TOWER_WAD_DATA),
                     (ICON_DATA_AT, ICON_STAND_IN)):
        _put(image, at, data)
    icon = _tpl(RGB5A3, ICON_SIDE, ICON_SIDE)
    _put(image, ICON_SIZE_FIELD, struct.pack(">I", len(icon)))
    if len(image) < ICON_DATA_AT + len(icon):
        image.extend(bytes(ICON_DATA_AT + len(icon) - len(image)))
    _put(image, ICON_DATA_AT, icon)

    vectors = json.loads(REHEARSAL_VECTORS.read_text(encoding="utf-8"))
    if vectors["schema"] != VECTORS_SCHEMA:
        raise AssertionError(f"the rehearsal vectors are of schema {vectors['schema']}")
    digest = hashlib.sha256(image).hexdigest()
    if (len(image), digest) != (vectors["iconIsoLength"], vectors["iconIsoSha256"]):
        raise AssertionError(f"the icon disc is {len(image)} bytes of SHA-256 {digest}, not the "
                             f"rehearsal vectors' {vectors['iconIsoLength']} bytes of "
                             f"{vectors['iconIsoSha256']}")
    return bytes(image)


def _file_table(entries: Sequence[tuple[str, bool, int, int]]) -> bytes:
    """A disc's file table holding `entries` (each a name, whether it is a folder, then a folder's
    parent and the index past its last entry, or a file's offset and size) below its root: the
    root's row, each entry's row, then the names, the root's empty one first, each ended by NUL."""
    rows = [struct.pack(">III", FOLDER_KIND, 0, len(entries) + 1)]
    names = bytearray(b"\0")
    for name, folder, offset, size in entries:
        kind = FOLDER_KIND if folder else 0
        rows.append(struct.pack(">III", kind | len(names), offset, size))
        names.extend(name.encode() + b"\0")
    return b"".join(rows) + bytes(names)


def _tpl(encoding: int, width: int, height: int) -> bytes:
    """The icon tests' TPL of one `width` by `height` image in `encoding`, an encoding of 32 bytes a
    tile."""
    data = bytearray(TPL_HEADER_LEN)
    _put(data, 0, struct.pack(">III", TPL_MAGIC, 1, TPL_TABLE_AT))
    _put(data, TPL_TABLE_AT, struct.pack(">I", TPL_IMAGE_HEADER_AT))
    _put(data, TPL_IMAGE_HEADER_AT, struct.pack(">HHII", height, width, encoding, TPL_HEADER_LEN))
    tiles = -(-width // TILE_SIDE) * -(-height // TILE_SIDE)
    for tile in range(tiles):
        data.extend(struct.pack(">H", TEXELS_IN_TURN[tile % len(TEXELS_IN_TURN)]) * TILE_TEXELS)
    return bytes(data)


def _put(data: bytearray, at: int, part: bytes) -> None:
    """Writes `part` over `data` from `at` on; what would reach past its end is refused."""
    if at + len(part) > len(data):
        raise ValueError(f"{len(part)} bytes at {at} reach past {len(data)} bytes")
    data[at:at + len(part)] = part


def runtime(folder: Path, version: str, game: Path, changed: bool = False) -> Path:
    """The game runtime of `version` for this system, written into `folder` by release.py's
    make_payload as a release writes one, with the program at `game` as its executable: the
    executable, `VERSION`, `portable.flag`, `data/config.json` and `data/text/en.json` (both `{}`)
    and `shaders/test.spv`. A `changed` runtime is the one a later release ships: its text table
    holds `{"rehearsal": true}`, `shaders/test.spv` is gone and `shaders/next.spv` is new. Its
    files are laid out in `folder/runtime-<version>/`, and the runtime is
    `folder/runtime-<version>.zip`, which must not be there yet."""
    inputs = folder / f"runtime-{version}"
    contents = {VERSION_FILE: f"{version}\n".encode(), PORTABLE_FLAG: b"", CONFIG_FILE: EMPTY_TABLE}
    if changed:
        contents.update({TEXT_FILE: CHANGED_TEXT, NEXT_SHADER: NEXT_SHADER_BYTES})
    else:
        contents.update({TEXT_FILE: EMPTY_TABLE, OLD_SHADER: OLD_SHADER_BYTES})
    files = [(Path(game), EXECUTABLE)]
    for name, data in contents.items():
        source = inputs / name
        source.parent.mkdir(parents=True, exist_ok=True)
        with open(source, "xb") as stream:
            stream.write(data)
        files.append((source, name))
    output = folder / f"runtime-{version}.zip"
    make_payload(output, files, version, COMMIT, PLATFORM, EXECUTABLE)
    return output


def launcher_file(program: Path, runtime_zip: Path, output: Path) -> Path:
    """The launcher file a release ships, written to the new file `output` by payload.py as the
    release scripts write one: the launcher program at `program` with `runtime_zip` appended as its
    runtime section."""
    payload.append_sections(Path(program), Path(output), [(payload.RUNTIME_SECTION,
                                                           Path(runtime_zip))])
    return Path(output)


def asset_stem(version: str, platform: str = PLATFORM) -> str:
    """What the name of every asset of the release of `version` for `platform` begins with."""
    return f"{ASSET_STEM}-{version}-{platform}"


def launcher_asset(version: str, platform: str = PLATFORM) -> str:
    """The asset that carries the launcher of `version` for `platform`: the program on Windows, an
    archive of it elsewhere."""
    return asset_stem(version, platform) + ("-launcher.exe" if platform == "windows-x64"
                                            else "-launcher.tar.gz")


def linux_member(version: str) -> str:
    """The one file the Linux launcher asset of `version` holds: the launcher program."""
    return asset_stem(version, "linux-x64") + "-launcher"


def checksums_asset(version: str, platform: str = PLATFORM) -> str:
    """The checksum list of the assets of the release of `version` for `platform`."""
    return asset_stem(version, platform) + ".sha256"


def signature_asset(version: str, platform: str = PLATFORM) -> str:
    """The signature of the checksum list of the release of `version` for `platform`."""
    return checksums_asset(version, platform) + ".sig"


def licences_asset(version: str, platform: str = PLATFORM) -> str:
    """The licences of the launcher of `version` for `platform`."""
    return asset_stem(version, platform) + "-licenses.zip"


def linux_asset(launcher: Path, version: str, output: Path) -> Path:
    """The Linux launcher asset of `version`, written to the new file `output`: a gzip-compressed
    tar archive whose one entry is the launcher file at `launcher`, named as the launcher takes it,
    a regular file anyone may run."""
    member = tarfile.TarInfo(linux_member(version))
    member.size = Path(launcher).stat().st_size
    member.mode = LAUNCHER_MODE
    with open(launcher, "rb") as data, tarfile.open(output, "x:gz") as archive:
        archive.addfile(member, data)
    return Path(output)


def has_prerelease(version: str) -> bool:
    """Whether `version` carries prerelease identifiers: a `-` before any build metadata."""
    return "-" in version.split("+", 1)[0]


def _asset_row(base: str, tag: str, name: str, data: bytes) -> dict:
    """An uploaded asset named `name` holding `data`, of the release tagged `tag`, served from
    `base`, under GitHub's keys."""
    if not base.endswith("/"):
        raise ValueError(f"a base URL ends with '/', not {base!r}")
    escaped = [part.replace("+", ESCAPED_PLUS) for part in (tag, name)]
    return {"name": name, "state": UPLOADED, "size": len(data),
            "digest": DIGEST_PREFIX + hashlib.sha256(data).hexdigest(),
            "browser_download_url": f"{base}{REPOSITORY}/releases/download/{escaped[0]}/"
                                    f"{escaped[1]}"}


def release_row(base: str, version: str, platform: str, files: Mapping[str, bytes]) -> dict:
    """The row GitHub's releases list gives a release of `version` for `platform` served from
    `base` (`https://github.com/` or a loopback feed's base), carrying `files` (each asset's name
    and bytes, every name one of that release's) in the order of their names, as GitHub lists
    them; labelled a prerelease when `version` carries prerelease identifiers, without notes."""
    tag = TAG_PREFIX + version
    stem = asset_stem(version, platform)
    assets = []
    for name in sorted(files):
        if not name.startswith(stem):
            raise ValueError(f"{name} is no asset of {version} for {platform}")
        assets.append(_asset_row(base, tag, name, files[name]))
    return {"tag_name": tag, "draft": False, "prerelease": has_prerelease(version),
            "assets": assets, "body": None}


def alpha_row(version: str) -> dict:
    """The row of a release of the alpha installer of `version`, as each was published: for both
    platforms the runtime zip, the setup, its licences zip and the checksum list of those three, in
    the order of their names, nothing of the launcher's, no prerelease label. Each asset holds a
    stand-in naming it, which its size and digest give."""
    tag = TAG_PREFIX + version
    assets = []
    for platform in ALPHA_PLATFORMS:
        stem = asset_stem(version, platform)
        listed = [stem + suffix for suffix in (ALPHA_SETUPS[platform], ALPHA_LICENCES,
                                               ALPHA_RUNTIME)]
        rows = [_asset_row(GITHUB_BASE, tag, name, f"stand-in for {name}\n".encode())
                for name in listed]
        lines = "".join(f"{row['digest'][len(DIGEST_PREFIX):]}  {row['name']}\n" for row in rows)
        assets.append(_asset_row(GITHUB_BASE, tag, stem + ALPHA_LIST, lines.encode()))
        assets.extend(rows)
    assets.sort(key=lambda asset: asset["name"])
    return {"tag_name": tag, "draft": False, "prerelease": False, "assets": assets, "body": None}


@dataclass(frozen=True)
class Request:
    """A request the loopback feed was sent: its method, its target as sent (path and query) and
    its headers in the order they came."""
    method: str
    target: str
    headers: tuple[tuple[str, str], ...]


class _FeedServer(ThreadingHTTPServer):
    """The feed's HTTP server, which says nothing of a client that went away mid-answer, as a
    launcher killed mid-download does."""

    daemon_threads = True

    def __init__(self, feed: LoopbackFeed) -> None:
        super().__init__(("127.0.0.1", 0), _FeedHandler)
        self.feed = feed

    def handle_error(self, request, client_address) -> None:
        if not isinstance(sys.exc_info()[1], ConnectionError):
            super().handle_error(request, client_address)


class _FeedHandler(BaseHTTPRequestHandler):
    """Answers one request of the loopback feed, as GitHub answers it, and closes the connection."""

    protocol_version = "HTTP/1.1"

    def do_GET(self) -> None:
        feed = self.server.feed
        feed._record(Request(self.command, self.path, tuple(self.headers.items())))
        status, headers, body = feed._answer(self.path)
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, format, *args) -> None:
        pass


class LoopbackFeed:
    """A release feed on 127.0.0.1 and an unused port, laid out as GitHub's: the releases list at
    `<base>repos/<repository>/releases?per_page=100&page=<n>`, a page of 100 rows at a time, and
    each published release's downloads at `<base><repository>/releases/download/<tag>/<name>`,
    redirected once to `<base>assets/<name>`, which serves the bytes. Every request is kept. It
    serves from a thread of its own until `close`."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._rows: list[dict] = []
        self._files: dict[str, bytes] = {}
        self._downloads: set[tuple[str, str]] = set()
        self._requests: list[Request] = []
        self._server = _FeedServer(self)
        self.base = f"http://127.0.0.1:{self._server.server_address[1]}/"
        self._thread = threading.Thread(target=self._server.serve_forever, name="loopback-feed",
                                        daemon=True)
        self._thread.start()

    def publish(self, rows: Sequence[dict], files: Mapping[str, bytes]) -> None:
        """Serves `rows` as the releases list, in their order, and `files`, each asset's name and
        bytes, as the downloads of the rows' assets of those names."""
        downloads = {(row["tag_name"], asset["name"]) for row in rows
                     for asset in row.get("assets", []) if asset["name"] in files}
        with self._lock:
            self._rows, self._files, self._downloads = list(rows), dict(files), downloads

    @property
    def requests(self) -> tuple[Request, ...]:
        """Every request the feed was sent, in the order they came."""
        with self._lock:
            return tuple(self._requests)

    def close(self) -> None:
        """Stops serving and lets the port go."""
        self._server.shutdown()
        self._server.server_close()
        self._thread.join()

    def _record(self, request: Request) -> None:
        with self._lock:
            self._requests.append(request)

    def _answer(self, target: str) -> tuple[int, list[tuple[str, str]], bytes]:
        """The status, headers and body the feed answers `target` with; 404 for any other."""
        parts = urlsplit(target)
        path = unquote(parts.path)
        with self._lock:
            if path == f"/repos/{REPOSITORY}/releases":
                page = re.fullmatch(f"per_page={PAGE_LEN}&page=(?P<page>[1-9][0-9]*)",
                                    parts.query)
                if page:
                    first = (int(page["page"]) - 1) * PAGE_LEN
                    rows = self._rows[first:first + PAGE_LEN]
                    return 200, [("Content-Type", JSON_TYPE)], json.dumps(rows).encode()
            elif not parts.query and path.startswith(f"/{REPOSITORY}/releases/download/"):
                tag, _, name = path[len(f"/{REPOSITORY}/releases/download/"):].partition("/")
                if (tag, name) in self._downloads:
                    return 302, [("Location", f"{self.base}assets/{quote(name, safe='')}")], b""
            elif not parts.query and path.startswith("/assets/"):
                data = self._files.get(path[len("/assets/"):])
                if data is not None:
                    return 200, [("Content-Type", OCTET_TYPE)], data
        return 404, [], b""


@dataclass(frozen=True)
class Line:
    """A line a launcher wrote, without its line end, and when it was read, by `time.monotonic`."""
    at: float
    text: str


@dataclass(frozen=True)
class Run:
    """A launcher's run: its command, its exit code, when it started and exited, what it and the
    copy it handed over to wrote to each stream, line by line, and that copy's process id."""
    command: tuple[str, ...]
    code: int
    started: float
    exited: float
    out: tuple[Line, ...]
    err: tuple[Line, ...]
    handed_over: int | None

    @property
    def stdout(self) -> str:
        """What was written to the output, as text."""
        return _joined(self.out)

    @property
    def stderr(self) -> str:
        """What was written to the errors, as text."""
        return _joined(self.err)


def _joined(lines: Sequence[Line]) -> str:
    return "".join(line.text + "\n" for line in lines)


def _reader(stream, lines: list[Line], heard: Callable[[str], None] | None = None
            ) -> threading.Thread:
    """A started thread that keeps each line `stream` gives, with when it was read, until the
    stream's end, and tells `heard` of each."""
    def read() -> None:
        try:
            for raw in iter(stream.readline, b""):
                line = Line(time.monotonic(), raw.decode("utf-8", "backslashreplace")
                            .rstrip("\r\n"))
                lines.append(line)
                if heard is not None:
                    heard(line.text)
        except (OSError, ValueError):
            pass  # the stream was closed under it, after the run was ended
    thread = threading.Thread(target=read, name="launcher-output", daemon=True)
    thread.start()
    return thread


def run_launcher(command: Sequence[str], env: Mapping[str, str] | None,
                 timeout: float = LAUNCHER_TIMEOUT) -> Run:
    """Runs a launcher, `command` with the environment `env`, without a window, tethered to this
    process, and reads both its streams to their end, which the copy it hands over to shares, so a
    run that hands over ends once that copy has exited too. The run is reaped only then: the copy
    waits for it by its process id, which on Linux names it only until it is reaped, so a run
    reaped as it exited could be gone before that copy looks. Past `timeout` seconds the run and
    the copy it named are ended and the test fails with what they wrote."""
    command = tuple(str(part) for part in command)
    deadline = time.monotonic() + timeout
    out: list[Line] = []
    err: list[Line] = []
    handed: list[int] = []

    def heard(text: str) -> None:
        found = HANDED_OVER.fullmatch(text)
        if found and not handed:
            handed.append(int(found["pid"]))

    started = time.monotonic()
    process = process_tree.start_tethered(list(command), stdin=subprocess.DEVNULL,
                                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                          env=None if env is None else dict(env),
                                          creationflags=NO_WINDOW, start_new_session=not WINDOWS)
    readers = [_reader(process.stdout, out, heard), _reader(process.stderr, err)]
    exits: list[float] = []
    watcher = _exit_watch(process, exits)
    for reader in readers:
        reader.join(max(0.0, deadline - time.monotonic()))
    code = exited = None
    if not any(reader.is_alive() for reader in readers):
        try:
            code = process.wait(timeout=max(0.0, deadline - time.monotonic()))
            exits.append(time.monotonic())
            watcher.join(END_GRACE)
            exited = min(exits)
        except subprocess.TimeoutExpired:
            pass
    late = code is None
    if late:
        _end(process, handed[0] if handed else None)
    for reader, stream in zip(readers, (process.stdout, process.stderr)):
        reader.join(END_GRACE)
        if not reader.is_alive():  # a stream still being read is left to its reader
            stream.close()
    if late:
        raise AssertionError(f"{' '.join(command)} ran past its {timeout} s"
                             + (f", handing over to {handed[0]}" if handed else "")
                             + f"; it wrote:\n{_joined(out)}and on its errors:\n{_joined(err)}")
    return Run(command, code, started, exited, tuple(out), tuple(err),
               handed[0] if handed else None)


def _exit_watch(process: subprocess.Popen, exits: list[float]) -> threading.Thread:
    """A started thread that notes in `exits`, by `time.monotonic`, when `process` exits, without
    reaping it: Windows' wait leaves the process to the handle this process holds, and on Linux
    waitid is told not to take the exit's status. A process reaped first is noted as it is found
    gone."""
    def watch() -> None:
        try:
            if WINDOWS:
                process.wait()
            else:
                os.waitid(os.P_PID, process.pid, os.WEXITED | os.WNOWAIT)
        except ChildProcessError:
            pass  # reaped already, by the wait that followed the end of its streams
        exits.append(time.monotonic())
    thread = threading.Thread(target=watch, name="launcher-exit", daemon=True)
    thread.start()
    return thread


def _end(process: subprocess.Popen, handed_over: int | None) -> None:
    """Ends a run past its deadline, and the copy it handed over to, and nothing else: on Linux the
    run's process group, which that copy joined, while it is still the run's; on Windows the run's
    tree while it runs, then that copy's while it runs in the job this process's tethered children
    join."""
    if WINDOWS:
        if process.poll() is None:
            _taskkill(process.pid)
        if handed_over is not None:
            _end_windows_descendant(handed_over)
    elif process.poll() is None or _in_group(handed_over, process.pid):
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    try:
        process.wait(timeout=END_GRACE)
    except subprocess.TimeoutExpired:
        pass


def _taskkill(pid: int) -> None:
    """Ends the process `pid` and every process under it."""
    try:
        subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True,
                       check=False, creationflags=NO_WINDOW, timeout=END_GRACE)
    except subprocess.TimeoutExpired:
        pass


def _in_group(pid: int | None, group: int) -> bool:
    """Whether the process `pid` runs in the process group `group`, which then is still the one the
    run started, since a group's id is never another process's while a process is in it."""
    if pid is None:
        return False
    try:
        stat = Path(f"/proc/{pid}/stat").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return False
    return int(stat[stat.rfind(")") + 1:].split()[2]) == group


def _end_windows_descendant(pid: int) -> None:
    """Ends the process `pid` and its tree when it runs in the job this process's tethered children
    join, so that a process id another program took in the meantime is never ended; the handle
    held over the check keeps the id from passing to another process before the end."""
    from ctypes import wintypes

    job = process_tree._windows_job()
    if not job:
        return
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.IsProcessInJob.restype = wintypes.BOOL
    kernel32.IsProcessInJob.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                        ctypes.POINTER(wintypes.BOOL)]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return
    try:
        inside = wintypes.BOOL()
        if kernel32.IsProcessInJob(handle, job, ctypes.byref(inside)) and inside:
            _taskkill(pid)
    finally:
        kernel32.CloseHandle(handle)
