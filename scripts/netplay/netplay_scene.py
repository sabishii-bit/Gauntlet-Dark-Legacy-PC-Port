#!/usr/bin/env python3
"""Launch two playable game windows connected through iroh.

    python scripts/netplay/netplay_scene.py
    python scripts/netplay/netplay_scene.py --scenario level-g1 --build
    python scripts/netplay/netplay_scene.py --seconds 45
    python scripts/netplay/netplay_scene.py --scenario netplay-tower-shop --host-players 2

Both peers run the actual gameplay scene from the same agreed inputs at 60 Hz.
The native campaign owns travel, secret returns and the post-level tally/shop.
Add --internet to enable public relay connectivity; a same-machine run does not
establish Internet latency or cross-router compatibility.
The host accepts keyboard/controller input; the guest uses keyboard/mouse only
so one controller cannot drive both windows. Click a window to steer its player.
With --host-players 2 the host seats a second character: the first plays on the
first controller and the second on the keyboard.
Start on a controller or Escape opens the Tower Menu (the Game Menu in a level) over
a window while the game continues for everyone; its Leave Game closes that window.
The other window then stays open, playing on or showing that the room closed, until
it is closed in turn: by its own Leave Game, or by Escape once its online game has
ended. Settings and test characters' saves are isolated under build/netplay/scene-*.
"""

from __future__ import annotations

import argparse
import contextlib
import copy
import hashlib
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))  # the top-level helpers
import devenv
import netplay_test
import scenario

ROOT = devenv.ROOT


def asset_digest(root: pathlib.Path) -> str:
    """Hash native paths/content, independent of host filesystem order or casing."""
    if not root.is_dir():
        raise ValueError(f"No assets found under {root}")

    def unreadable(error: OSError) -> None:
        raise error

    entries = {}
    for directory, directories, files in os.walk(root, followlinks=False, onerror=unreadable):
        for name in directories + files:
            path = pathlib.Path(directory) / name
            info = path.lstat()
            if (stat.S_ISLNK(info.st_mode) or
                    getattr(info, "st_file_attributes", 0) &
                    getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0)):
                raise ValueError(f"Linked assets are not supported by this test: {path}")
        for name in files:
            path = pathlib.Path(directory) / name
            key = path.relative_to(root).as_posix().casefold()
            if key in entries:
                raise ValueError(f"Ambiguous asset casing: {key}")
            entries[key] = path
    if not entries:
        raise ValueError(f"No assets found under {root}")
    digest = hashlib.sha256(b"gdl-native-tree-v1\0")
    for name, path in sorted(entries.items()):
        before = path.stat()
        content = hashlib.sha256()
        with path.open("rb") as stream:
            for block in iter(lambda: stream.read(1024 * 1024), b""):
                content.update(block)
        after = path.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise ValueError(f"Asset changed while hashing: {path}")
        encoded = name.encode("utf-8")
        digest.update(len(encoded).to_bytes(4, "little"))
        digest.update(encoded)
        digest.update(before.st_size.to_bytes(8, "little"))
        digest.update(content.digest())
    return digest.hexdigest()


HOST_PLAYER_CHOICES = (1, 2)
COLOR_CODES = ("YEL", "BLU", "RED", "GRE")
SECOND_HOST_CLASSES = ("WIZ", "ARC", "VAL", "WAR")
SECOND_HOST_NAME = "HOST2"
POLL_SECONDS = 0.1
LEAVE_GRACE_SECONDS = 5.0


def guest_color(color: str) -> str:
    return "BLU" if color != "BLU" else "RED"


def test_scenario(source: dict, guest: bool, host_players: int = 1) -> dict:
    if source.get("screen", "tower") != "tower" or len(source.get("party", [])) != 1:
        raise ValueError("Choose a gameplay scenario containing exactly one local character")
    if host_players not in HOST_PLAYER_CHOICES:
        raise ValueError("The host seats one or two local characters")
    result = copy.deepcopy(source)
    result["welcome"] = False
    member = result["party"][0]
    member.pop("slot", None)
    member["player"] = 0  # physical input slot; OnlineParty maps this to the room seat
    member["name"] = "GUEST" if guest else "HOST"
    color = str(member.get("color", COLOR_CODES[0])).upper()
    if guest:
        member["color"] = guest_color(color)
    elif host_players == 2:
        second = copy.deepcopy(member)
        second["player"] = 1
        second["name"] = SECOND_HOST_NAME
        taken = {color, guest_color(color)}
        second["color"] = next(code for code in COLOR_CODES if code not in taken)
        own_class = str(member.get("class", "WAR")).upper()
        second["class"] = next(code for code in SECOND_HOST_CLASSES if code != own_class)
        result["party"].append(second)
    return result


def control_players(guest: bool, host_players: int = 1) -> list:
    if guest:
        local = [{"device": "keyboard", "rumble": False}]
    elif host_players == 2:
        local = [{"device": "", "rumble": True}, {"device": "keyboard", "rumble": False}]
    else:
        local = [{"device": "", "rumble": True}]
    return local + [{"device": "none"} for _ in range(len(local), 4)]


def test_config(source: dict, guest: bool, fps: int, mixed_video: bool = False,
                host_players: int = 1, saves: str = "") -> dict:
    result = copy.deepcopy(source)
    result["display"].update(windowWidth=800, windowHeight=560, windowMode="windowed",
                             vsync=True, maxFrameRate=fps, sampleCount=1)
    result["timing"].update(tickRate=60, gameplayFrameRate=fps)
    if mixed_video and guest:
        result["display"].update(windowWidth=960, windowHeight=540, maxFrameRate=60,
                                 bloom=True, ambientOcclusion=True, depthOfField=True,
                                 sampleCount=4)
        result["timing"]["gameplayFrameRate"] = 60
        result["camera"]["horizontalFovDegrees"] = 80
    result["controls"]["players"] = control_players(guest, host_players)
    if saves:
        result["save"]["directory"] = saves
    return result


def build(directory: pathlib.Path, jobs: int) -> None:
    options = ";".join(f"--x-{name}-root={(directory / ('vcpkg-' + name)).as_posix()}"
                       for name in ("buildtrees", "packages"))
    devenv.run(["cmake", "--preset", devenv.release_preset(), "-B", str(directory),
                "-DGDL_ENABLE_NETPLAY=ON", "-DGDL_BUILD_TESTS=OFF", "-DVCPKG_MANIFEST_FEATURES=",
                f"-DVCPKG_INSTALL_OPTIONS={options}"])
    devenv.run(["cmake", "--build", str(directory), "--target", "gauntlet",
                "--parallel", str(jobs)])


def log_text(path: pathlib.Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def reports_failure(text: str) -> bool:
    return "ERROR" in text or "Connection failed" in text or "Online scene stopped" in text


def stopped(process: subprocess.Popen, path: pathlib.Path) -> RuntimeError:
    return RuntimeError(f"Game stopped or reported a failure (exit {process.poll()}): {path}")


def healthy(process: subprocess.Popen, path: pathlib.Path) -> str:
    text = log_text(path)
    if process.poll() is not None or reports_failure(text):
        raise stopped(process, path)
    return text


def leaving(failing: tuple, others: list) -> tuple:
    deadline = time.monotonic() + LEAVE_GRACE_SECONDS
    while time.monotonic() < deadline and failing[0].poll() in (None, 0):
        closed = next((window for window in others if window[0].poll() is not None), None)
        if closed is not None:
            return closed
        time.sleep(POLL_SECONDS)
    raise stopped(*failing)


def watch_until_closed(windows: list) -> None:
    leaver = None
    while leaver is None:
        leaver = next((window for window in windows if window[0].poll() is not None), None)
        if leaver is None:
            failing = next((window for window in windows
                            if reports_failure(log_text(window[1]))), None)
            if failing is not None:
                leaver = leaving(failing, [window for window in windows if window is not failing])
            else:
                time.sleep(POLL_SECONDS)
    if leaver[0].returncode != 0:
        raise RuntimeError(f"Game exited with {leaver[0].returncode}: {leaver[1]}")
    survivors = [window for window in windows if window is not leaver]
    if any(process.poll() is None for process, _ in survivors):
        print(f"The {leaver[1].parent.name} left the game. The other window stays open until "
              "it is closed.", flush=True)
    while any(process.poll() is None for process, _ in survivors):
        time.sleep(POLL_SECONDS)
    for process, path in survivors:
        if process.returncode != 0:
            raise RuntimeError(f"Game exited with {process.returncode}: {path}")


def stage(text: str) -> tuple[str, int] | None:
    stages = list(re.finditer(r"Native online stage loaded: ([A-Z][0-9]+) "
                              r"\(epoch ([0-9]+), peer [0-9]+\)", text))
    if not stages or int(stages[-1][2]) == 0:
        return None
    return stages[-1][1], int(stages[-1][2])


def progress(text: str) -> tuple[int, int] | None:
    """Actual completed native ticks in the latest loaded stage, not snapshots."""
    stages = list(re.finditer(r"Native online stage loaded: [A-Z][0-9]+ "
                              r"\(epoch ([0-9]+), peer [0-9]+\)", text))
    if not stages:
        return None
    loaded = stages[-1]
    samples = list(re.finditer(r"Native online progress: epoch ([0-9]+) tick ([0-9]+) "
                               r"\((?:host|guest)\)", text[loaded.end():]))
    if not samples or int(loaded[1]) == 0 or int(samples[-1][1]) != int(loaded[1]):
        return None
    return int(samples[-1][1]), int(samples[-1][2])


def playing(text: str, expected_level: str = "") -> bool:
    loaded, completed = stage(text), progress(text)
    return bool(loaded and completed and completed[1] > 0 and
                (not expected_level or loaded[0] == expected_level))


def ready_pair(texts: list[str], expected_level: str = "") -> bool:
    return (len(texts) == 2 and all(playing(text, expected_level) for text in texts) and
            stage(texts[0]) == stage(texts[1]))


def advancing(first: tuple[int, int] | None, latest: tuple[int, int] | None) -> bool:
    # A later scene still has to execute a native tick. Loading a new epoch or
    # showing its first frame does not establish simulation progress.
    return first is not None and latest is not None and latest[1] > 0 and latest > first


def run(executable: pathlib.Path, assets: pathlib.Path, directory: pathlib.Path,
        source: dict, content: str, fps: int, seconds: int, validation: bool,
        expected_level: str = "", mixed_video: bool = False, internet: bool = False,
        host_players: int = 1) -> None:
    defaults = json.loads((ROOT / "data/config.json").read_text(encoding="utf-8"))
    with contextlib.ExitStack() as stack:
        endpoint = "internet" if internet else "local"
        invitation = directory / "invitation.txt"
        stack.callback(invitation.unlink, missing_ok=True)

        def launch(guest: bool, code: str = ""):
            role = "guest" if guest else "host"
            local = directory / role
            local.mkdir()
            data = local / "data"
            data.mkdir()
            shutil.copytree(ROOT / "data/text", data / "text")
            saves = (local / "saves").as_posix()
            (data / "config.json").write_text(
                json.dumps(test_config(defaults, guest, fps, mixed_video, host_players, saves)),
                encoding="utf-8")
            selection = local / "scenario.json"
            selection.write_text(json.dumps(test_scenario(source, guest, host_players)),
                                 encoding="utf-8")
            path = local / "game.log"
            stream = stack.enter_context(path.open("w", encoding="utf-8"))
            command = [str(executable), "--assets", str(assets), "--data", str(data),
                       "--scenario", str(selection), "--netplay-test", endpoint,
                       "--netplay-content", content, "--netplay-auto-start"]
            if code:
                command.extend(["--netplay-room", code])
            else:
                command.extend(["--netplay-invite", str(invitation)])
            if validation:
                command.append("--validation")
            process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                       stdout=stream, stderr=subprocess.STDOUT,
                                       creationflags=subprocess.CREATE_NO_WINDOW
                                       if sys.platform == "win32" else 0)
            stack.callback(netplay_test.stop, process)
            print(f"{role.title()} PID {process.pid}; log: {path}", flush=True)
            return process, path

        host = launch(False)
        netplay_test.wait_invitation(host[0], invitation, host[1])
        guest = launch(True, str(invitation))
        print("Invitation ready. Waiting for the guest to connect and both stages to load...", flush=True)
        deadline = time.monotonic() + 90
        while True:
            texts = [healthy(*child) for child in (host, guest)]
            if ready_pair(texts, expected_level):
                initial = [progress(text) for text in texts]
                break
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Stage loading timed out: {directory}")
            time.sleep(POLL_SECONDS)
        print("Both native scenes are advancing. Start or Escape opens the Tower or Game Menu;\n"
              "the game continues. Leave Game closes a window, and the other stays open until\n"
              "it is closed too. Campaign travel, secret returns and tally/shop use the native\n"
              "flow. Character saves stay in the test folder.", flush=True)
        if not seconds:
            watch_until_closed([host, guest])
            return
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if any(child[0].poll() is not None for child in (host, guest)):
                raise RuntimeError(f"Game exited before the {seconds}s check completed: {directory}")
            for child in (host, guest):
                healthy(*child)
            time.sleep(POLL_SECONDS)
        final = [progress(healthy(*child)) for child in (host, guest)]
        if not all(advancing(first, latest) for first, latest in zip(initial, final)):
            raise RuntimeError(f"Host/guest native ticks did not advance: {initial} -> {final}")
        print(f"Completed {seconds}s of live native gameplay; completed ticks {initial} -> {final}.",
              flush=True)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--scenario", default="netplay-g1")
    parser.add_argument("--assets", type=pathlib.Path, default=ROOT / "assets/GUNE5D/Gauntlet")
    parser.add_argument("--build-dir", type=pathlib.Path, default=ROOT / "build/netplay")
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=1)
    parser.add_argument("--fps", type=int, choices=(30, 60), default=30)
    parser.add_argument("--seconds", type=int, default=0, help="stop after N playable seconds (0: manual)")
    parser.add_argument("--validation", action="store_true")
    parser.add_argument("--mixed-video", action="store_true",
                        help="guest uses 16:9, 80-degree FoV, 60 FPS, 4x AA and all post effects")
    parser.add_argument("--internet", action="store_true", help="enable iroh's public relays")
    parser.add_argument("--expect-level", default="",
                        help="require both windows to enter this level before timing the test")
    parser.add_argument("--host-players", type=int, choices=HOST_PLAYER_CHOICES, default=1,
                        help="2 seats a second host character on the keyboard, the first "
                             "on the first controller")
    args = parser.parse_args(argv)
    try:
        if args.seconds != 0 and args.seconds < 10:
            raise ValueError("--seconds must be 0 (manual) or at least 10 for progress checks")
        expected_level = args.expect_level.upper()
        if expected_level and not re.fullmatch(r"[A-Z][0-9]{1,2}", expected_level):
            raise ValueError("--expect-level must be a native level name such as G1")
        directory = args.build_dir.resolve()
        if args.build:
            build(directory, args.jobs)
        executable = directory / "bin" / ("gauntlet.exe" if sys.platform == "win32" else "gauntlet")
        if not executable.is_file():
            raise ValueError(f"{executable} is missing; add --build")
        source = json.loads(scenario.resolve_scenario(args.scenario).read_text(encoding="utf-8"))
        test_scenario(source, False, args.host_players)
        assets = args.assets.resolve()
        print(f"Checking native asset identity: {assets}", flush=True)
        content = asset_digest(assets)
        logs = pathlib.Path(tempfile.mkdtemp(prefix="scene-", dir=directory))
        print(f"Test files: {logs}", flush=True)
        run(executable, assets, logs, source, content, args.fps, args.seconds, args.validation,
            expected_level, args.mixed_video, args.internet, args.host_players)
        return 0
    except (OSError, ValueError, RuntimeError) as error:
        print(f"Netplay scene test failed: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
