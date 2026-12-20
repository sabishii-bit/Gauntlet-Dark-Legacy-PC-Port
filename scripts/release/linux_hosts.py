from __future__ import annotations

import io
import json
import os
from pathlib import Path, PurePosixPath
import posixpath
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from typing import Dict, List, NamedTuple, Optional, Sequence, Tuple
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import payload

ARCH_BASE = "archlinux@sha256:41533ff3bb032b592d715e3b9cb77853bb2135778af096eb618cec6e80eac08c"
UBUNTU_BASE = "ubuntu@sha256:b70dd3c4c01054b2d52f59986b17a9b070612a0a8eee1bc8a8dde885bd120e18"
VALVE_MIRROR = "https://steamdeck-packages.steamos.cloud/archlinux-mirror/$repo/os/$arch"
VALVE_REPOSITORIES = ("jupiter", "holo", "core", "extra")
STEAMOS_RELEASES = ("3.7", "3.8", "3.9")
STEAMOS_PACKAGES = (
    "filesystem bash coreutils util-linux grep sed gawk findutils which procps-ng glibc "
    "gcc-libs gtk3 glib2 libsoup3 dbus mesa libglvnd vulkan-icd-loader spirv-tools libx11 "
    "libxcb libxkbcommon wayland fontconfig freetype2 harfbuzz xorg-server-xvfb xorg-xauth "
    "xdg-utils adwaita-icon-theme adwaita-cursors cantarell-fonts ttf-dejavu noto-fonts")
UBUNTU_HOST_PACKAGES = (
    "xvfb xauth libgl1-mesa-dri libegl1 libgl1 libgles2 libgbm1 libx11-6 libx11-xcb1 libxcomposite1 "
    "libxcursor1 libxdamage1 libxext6 libxfixes3 libxi6 libxinerama1 libxrandr2 libxrender1 "
    "libxcb1 libxcb-render0 libxcb-shm0 libxkbcommon0 libwayland-client0 libwayland-cursor0 "
    "libwayland-egl1 libwayland-server0 libfontconfig1 libfreetype6 libharfbuzz0b libfribidi0 "
    "libexpat1 zlib1g libgpg-error0 libcom-err2 libdrm2 fonts-dejavu-core")
WEBKIT_PACKAGE = "libwebkit2gtk-4.1-0"
IMAGE_PREFIX = "gdl-linux-host"
USER = "1000:1000"
OUT_MODE = 0o777
CPUS = "4"
CHECK_TIMEOUT = 1800
BUILD_TIMEOUT = 3600
BUNDLE_LIBRARIES = ("libwebkit2gtk-4.1.so.0", "libgtk-3.so.0", "libglib-2.0.so.0",
                    "libsoup-3.0.so.0", "libjavascriptcoregtk-4.1.so.0")
LOADER_FAILURE = re.compile(r"version `[^']*' not found|cannot open shared object file")
GSTREAMER_MISSING = re.compile(r"GStreamer element \S+ not found")
DMABUF_DEFAULT = "Web engine defaults: WEBKIT_DISABLE_DMABUF_RENDERER=1"
CONTAINER_BUNDLE = "/home/player/.cache/io.github.sabishii-bit.gdl-launcher/bin/window/"
RUNTIME_BUNDLE = "/tmp/run/io.github.sabishii-bit.gdl-launcher/window/"
CHECKS_SCRIPT = r"""
set -u
M=/in/member
export HOME=/home/player XDG_STATE_HOME=/home/player/.local/state
mkdir -p "$HOME" /tmp/ld /out/logs
step() { echo "== $1 exit=$2" >> /out/steps.txt; }
"$M" --version > /out/logs/version.txt 2>&1; step version $?
"$M" --check-payload > /out/logs/payload.txt 2>&1; step payload $?
window() {
  name=$1; shift
  for try in 1 2; do
    rm -rf /tmp/ld/$name
    mkdir -p /tmp/ld/$name
    env "$@" LD_BIND_NOW=1 LD_DEBUG=files LD_DEBUG_OUTPUT=/tmp/ld/$name/out \
      timeout 300 xvfb-run -a -s "-screen 0 1280x800x24" "$M" --check-window \
      --diagnostic-log /out/logs/$name.report > /out/logs/$name.stderr 2>&1
    code=$?
    [ $code -eq 0 ] && break
    if [ $try -eq 1 ]; then
      cp /out/logs/$name.stderr /out/logs/$name.first.stderr
      step $name-first $code
    fi
  done
  step $name $code
}
window written
window reused
window gamescope GAMESCOPE_WAYLAND_DISPLAY=gamescope-0 XDG_SESSION_TYPE=x11
window modules GTK_IM_MODULE=Steam LD_LIBRARY_PATH=/nonexistent \
  GIO_EXTRA_MODULES=/usr/lib/gio/modules GTK_MODULES=canberra-gtk-module WEBKIT_FORCE_SANDBOX=1
mkdir -m 0700 -p /tmp/run
window noexec XDG_CACHE_HOME=/tmp/nx XDG_RUNTIME_DIR=/tmp/run
if [ -x /in/runtime/gauntlet ]; then
  ldd /in/runtime/gauntlet > /out/logs/game-ldd.txt 2>&1; step game-ldd $?
  /in/runtime/gauntlet --version > /out/logs/game-version.txt 2>&1; step game-version $?
fi
cp -r /tmp/ld /out/ld
cp -r "$XDG_STATE_HOME" /out/state 2>/dev/null
find /home/player/.cache /tmp/run -maxdepth 6 -type d > /out/logs/folders.txt 2>/dev/null
chmod -R a+rwX /out/* 2>/dev/null
exit 0
"""


class HostCheckError(RuntimeError):
    pass


class HostImage(NamedTuple):
    name: str
    tag: str
    steamos: bool
    webkit: bool


def docker(*arguments: str, timeout: int = CHECK_TIMEOUT, capture: bool = False,
           stdin: Optional[bytes] = None) -> subprocess.CompletedProcess:
    return subprocess.run(["docker", *arguments], check=True, timeout=timeout,
                          capture_output=capture, input=stdin)


def pacman_config(release: str) -> str:
    lines = ["[options]", "Architecture = x86_64", "SigLevel = Never", "CacheDir = /cache",
             "DisableSandbox"]
    for repository in VALVE_REPOSITORIES:
        lines += [f"[{repository}-{release}]", f"Server = {VALVE_MIRROR}"]
    return "\n".join(lines) + "\n"


def steamos_root_script(release: str) -> str:
    config = pacman_config(release).replace("$", "\\$")
    return (f'set -eu\nmkdir -p /target/var/lib/pacman /cache\nprintf "%s" "{config}" > '
            "/steamos.conf\npacman --root /target --dbpath /target/var/lib/pacman --config "
            f"/steamos.conf -Sy --noconfirm --needed {STEAMOS_PACKAGES}\n"
            "pacman --root /target --dbpath /target/var/lib/pacman -Q > "
            "/target/steamos-like-versions.txt\n"
            "if pacman --root /target --dbpath /target/var/lib/pacman -Q webkit2gtk-4.1; "
            "then exit 3; fi\nif find /target -name 'libwebkit2gtk-4.1.so*' | grep -q .; "
            "then exit 4; fi\ntar -C /target -c . > /out/root.tar\n")


def ubuntu_dockerfile(webkit: bool) -> str:
    packages = UBUNTU_HOST_PACKAGES + (f" {WEBKIT_PACKAGE}" if webkit else "")
    absent = "" if webkit else (
        " && ! dpkg -s libwebkit2gtk-4.1-0 libgtk-3-0t64 libsoup-3.0-0 >/dev/null 2>&1")
    return (f"FROM {UBUNTU_BASE}\nRUN apt-get update && DEBIAN_FRONTEND=noninteractive "
            f"apt-get install -y --no-install-recommends {packages}{absent} "
            "&& rm -rf /var/lib/apt/lists/*\n")


def build_images(scratch: Path, releases: Sequence[str] = STEAMOS_RELEASES) -> List[HostImage]:
    images = []
    for release in releases:
        tag = f"{IMAGE_PREFIX}:steamos-{release}"
        out = scratch / f"steamos-{release}"
        out.mkdir(parents=True)
        docker("run", "--rm", "--cpus", CPUS, "-v", f"{out.resolve()}:/out", ARCH_BASE, "sh",
               "-c", steamos_root_script(release), timeout=BUILD_TIMEOUT)
        docker("import", str(out / "root.tar"), tag, timeout=BUILD_TIMEOUT)
        (out / "root.tar").unlink()
        images.append(HostImage(f"steamos-{release}", tag, True, False))
    for webkit in (False, True):
        name = "ubuntu-webkit" if webkit else "ubuntu-bare"
        tag = f"{IMAGE_PREFIX}:{name}"
        docker("build", "--cpu-quota", "400000", "-t", tag, "-", timeout=BUILD_TIMEOUT,
               stdin=ubuntu_dockerfile(webkit).encode("utf-8"))
        images.append(HostImage(name, tag, False, webkit))
    return images


def extracted_member(release_folder: Path, version: str, into: Path) -> Path:
    asset = release_folder / payload.launcher_asset(version, payload.LINUX_PLATFORM)
    member_name = payload.linux_member(version)
    with tarfile.open(asset, "r:gz") as archive:
        member = archive.getmember(member_name)
        source = archive.extractfile(member)
        if source is None or not member.isreg():
            raise HostCheckError(f"{asset.name} holds no regular {member_name}")
        target = into / "member"
        with source, open(target, "xb") as written:
            shutil.copyfileobj(source, written)
    os.chmod(target, payload.LAUNCHER_MODE)
    return target


def extracted_runtime(member: Path, into: Path) -> Path:
    found = payload.read_sections(member, verify=True)
    (runtime,) = [section for section in found.sections
                  if section.name == payload.RUNTIME_SECTION]
    with open(member, "rb") as stream:
        stream.seek(runtime.offset)
        data = stream.read(runtime.size)
    folder = into / "runtime"
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        archive.extractall(folder)
    for library in [folder / "gauntlet", *(folder / "lib").glob("*.so*")]:
        if library.exists():
            os.chmod(library, payload.LAUNCHER_MODE)
    return folder


class ProcessTrace(NamedTuple):
    program: str
    objects: Tuple[str, ...]
    failures: Tuple[str, ...]
    ended: bool


def process_traces(folder: Path, bundle_prefix: str) -> List[ProcessTrace]:
    traces = []
    for out in sorted(folder.glob("out.*")):
        text = out.read_text(encoding="utf-8", errors="replace")
        started = re.search(r"(?:initialize program|transferring control): (\S+)", text)
        if started is None:
            continue
        program = started.group(1)
        if "/" not in program:
            continue
        program = posixpath.normpath(program if program.startswith("/")
                                     else posixpath.join(bundle_prefix, "usr", program))
        objects = tuple(sorted({posixpath.normpath(path) if path.startswith("/")
                                else posixpath.normpath(posixpath.join(bundle_prefix, "usr", path))
                                for path in re.findall(r"calling init: (\S+)", text)}))
        failures = tuple(sorted({line.split(":", 1)[-1].strip() for line in text.splitlines()
                                 if LOADER_FAILURE.search(line)}))
        traces.append(ProcessTrace(program, objects, failures, "calling fini" in text))
    return traces


def bundle_prefix_of(folders_listing: str, base: str) -> Optional[str]:
    for line in folders_listing.splitlines():
        if line.startswith(base) and re.fullmatch(r"[0-9a-f]{64}", line[len(base):]):
            return line
    return None


def window_findings(name: str, out: Path, steps: Dict[str, int], base: str) -> List[str]:
    findings = []
    if steps.get(name) != 0:
        stderr = (out / "logs" / f"{name}.stderr").read_text(encoding="utf-8", errors="replace")
        return [f"{name}: the window check exits {steps.get(name)}: {stderr[-2000:]}"]
    stderr = (out / "logs" / f"{name}.stderr").read_text(encoding="utf-8", errors="replace")
    if GSTREAMER_MISSING.search(stderr):
        findings.append(f"{name}: {GSTREAMER_MISSING.search(stderr).group(0)}")
    listing = (out / "logs" / "folders.txt").read_text(encoding="utf-8", errors="replace")
    prefix = bundle_prefix_of(listing, base)
    if prefix is None:
        return findings + [f"{name}: no bundle was placed under {base}"]
    traces = [trace for trace in process_traces(out / "ld" / name, prefix)
              if trace.program.startswith(prefix + "/")]
    if not any(trace.program.endswith("/WebKitWebProcess") for trace in traces):
        findings.append(f"{name}: no WebKitWebProcess of the bundle ran")
    for trace in traces:
        for failure in trace.failures:
            findings.append(f"{name}: {PurePosixPath(trace.program).name}: {failure}")
        for path in trace.objects:
            if PurePosixPath(path).name in BUNDLE_LIBRARIES and not path.startswith(prefix + "/"):
                findings.append(f"{name}: {PurePosixPath(trace.program).name} loaded the "
                                f"host's {path}")
            if name == "modules" and ("/gio/modules/" in path or "canberra" in path):
                findings.append(f"{name}: a host module was loaded: {path}")
        if name == "modules" and trace.program.endswith("/bwrap"):
            findings.append(f"{name}: the sandbox started")
    return findings


def entry_events(out: Path) -> str:
    log = out / "state" / "io.github.sabishii-bit.gdl-launcher" / "logs" / "entry.log"
    return log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""


def window_text(out: Path, name: str) -> str:
    paths = [*(out / "state").rglob("*.log"), out / "logs" / f"{name}.stderr",
             out / "logs" / f"{name}.report"]
    return "".join(path.read_text(encoding="utf-8", errors="replace")
                   for path in paths if path.is_file())


def image_findings(image: HostImage, out: Path, version: str) -> List[str]:
    steps = dict((line.split()[1], int(line.split("exit=")[1]))
                 for line in (out / "steps.txt").read_text(encoding="utf-8").splitlines())
    findings = []
    logs = out / "logs"
    if (steps.get("version"), (logs / "version.txt").read_text().strip()) != (0, version):
        findings.append(f"--version: {(logs / 'version.txt').read_text().strip()}")
    payload_lines = (logs / "payload.txt").read_text().splitlines()
    if (steps.get("payload"), payload_lines) != (0, [f"Verified {version} (linux-x64)",
                                                     "Features: none"]):
        findings.append(f"--check-payload: {payload_lines}")
    for name in ("written", "reused", "gamescope", "modules"):
        findings += window_findings(name, out, steps, CONTAINER_BUNDLE)
    findings += window_findings("noexec", out, steps, RUNTIME_BUNDLE)
    events = entry_events(out)
    for wanted in ("copy written path=" + CONTAINER_BUNDLE, "copy reused path=" + CONTAINER_BUNDLE,
                   "skip place=/tmp/nx/io.github.sabishii-bit.gdl-launcher/bin/window why=noexec",
                   "copy written path=" + RUNTIME_BUNDLE, "exec copy="):
        if wanted not in events:
            findings.append(f"the entry log lacks {wanted!r}")
    if DMABUF_DEFAULT not in window_text(out, "gamescope"):
        findings.append(f"the gamescope run's window log lacks {DMABUF_DEFAULT!r}")
    if image.steamos:
        ldd = (logs / "game-ldd.txt").read_text(errors="replace")
        if steps.get("game-ldd") != 0 or "not found" in ldd:
            findings.append(f"the game's libraries do not resolve: {ldd}")
        if steps.get("game-version") != 0:
            findings.append(f"gauntlet --version: {(logs / 'game-version.txt').read_text()}")
    return findings


def check_image(image: HostImage, member: Path, runtime: Path, out: Path,
                version: str) -> List[str]:
    out.mkdir(parents=True)
    out.chmod(OUT_MODE)
    arguments = ["run", "--rm", "--network", "none", "--cpus", CPUS, "--user", USER,
                 "--tmpfs", "/tmp/nx:noexec,mode=0700,uid=1000,gid=1000",
                 "--tmpfs", "/home/player:exec,mode=0700,uid=1000,gid=1000",
                 "-v", f"{member.resolve()}:/in/member:ro", "-v", f"{out.resolve()}:/out"]
    if image.steamos:
        arguments += ["-v", f"{runtime.resolve()}:/in/runtime:ro"]
    docker(*arguments, image.tag, "sh", "-c", CHECKS_SCRIPT)
    return image_findings(image, out, version)


def check_linux_hosts(release_folder: Path, version: str, work: Optional[Path] = None,
                      images: Optional[List[HostImage]] = None) -> Dict[str, List[str]]:
    if work is not None:
        work.mkdir(parents=True, exist_ok=True)
    scratch = Path(tempfile.mkdtemp(prefix="gdl-linux-hosts-", dir=work))
    member = extracted_member(release_folder, version, scratch)
    runtime = extracted_runtime(member, scratch)
    images = images or build_images(scratch / "images")
    results = {image.name: check_image(image, member, runtime, scratch / "out" / image.name,
                                       version) for image in images}
    (scratch / "results.json").write_text(json.dumps(results, indent=1), encoding="utf-8")
    print(f"check-linux-hosts: logs in {scratch}")
    failed = {name: findings for name, findings in results.items() if findings}
    if failed:
        raise HostCheckError("\n".join(f"{name}: {finding}" for name, findings in failed.items()
                                       for finding in findings))
    return results
