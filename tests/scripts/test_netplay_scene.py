import contextlib
import copy
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts" / "netplay"))
import netplay_scene

TOWER_STAGE = "L1"
WINDOW_INVITATION = "gdl1-window"
HOST_PEER, GUEST_PEER = 1, 2
TERMINATED = 1
CRASHED = 3
ROOM_CLOSED = "ERROR Online stage stopped at epoch 1: Room closed"
DESYNCED = "ERROR Online stage stopped at epoch 1: Native simulation could not safely continue"


class LoadedWindow:
    def __init__(self, command, stdout, **options):
        self.command = command
        self.pid = len(command)
        self.returncode = None
        self.terminated = False
        self.stdout = stdout
        if "--netplay-invite" in command:
            pathlib.Path(self.argument("--netplay-invite")).write_text(WINDOW_INVITATION,
                                                                       encoding="utf-8")
            peer, self.role = HOST_PEER, "host"
        else:
            peer, self.role = GUEST_PEER, "guest"
        self.report(f"Native online stage loaded: {TOWER_STAGE} (epoch 1, peer {peer})\n"
                    f"Native online progress: epoch 1 tick 1 ({self.role})")

    def argument(self, name):
        return self.command[self.command.index(name) + 1]

    def report(self, line):
        self.stdout.write(line + "\n")
        self.stdout.flush()

    def poll(self):
        return self.returncode

    def wait(self, timeout=None):
        return self.returncode

    def terminate(self):
        self.terminated = True
        self.returncode = TERMINATED

    def kill(self):
        self.terminate()

    def close(self, code=0):
        self.returncode = code


class WindowClock:
    LIMIT_SECONDS = 600.0
    DIGITS = 6

    def __init__(self, windows, plan):
        self.windows = windows
        self.plan = sorted(plan, key=lambda step: step[0])
        self.now = 0.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now = round(self.now + seconds, self.DIGITS)
        if self.now > self.LIMIT_SECONDS:
            raise AssertionError("the script never stopped watching the windows")
        while self.plan and self.plan[0][0] <= self.now:
            self.plan.pop(0)[1](self.windows)


class PlayableSceneTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="netplay scene ")
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)

    def test_digest_uses_contents_paths_and_case_independent_order(self):
        one, two = self.root / "one", self.root / "two"
        one.mkdir()
        two.mkdir()
        (one / "B.WAD").write_bytes(b"second")
        (one / "a.ngc").write_bytes(b"first")
        (two / "A.NGC").write_bytes(b"first")
        (two / "b.wad").write_bytes(b"second")
        original = netplay_scene.asset_digest(one)
        self.assertEqual(original, netplay_scene.asset_digest(two))
        (two / "A.NGC").write_bytes(b"other")
        self.assertNotEqual(original, netplay_scene.asset_digest(two))
        (two / "A.NGC").write_bytes(b"first")
        (two / "b.wad").rename(two / "c.wad")
        self.assertNotEqual(original, netplay_scene.asset_digest(two))

    def test_missing_or_empty_asset_tree_cannot_match(self):
        for path in (self.root, self.root / "missing"):
            with self.assertRaisesRegex(ValueError, "No assets"):
                netplay_scene.asset_digest(path)

    def test_unreadable_asset_directory_does_not_produce_a_partial_identity(self):
        def broken_walk(root, *, followlinks, onerror):
            onerror(PermissionError("cannot enumerate native assets"))
            return iter(())

        with mock.patch.object(netplay_scene.os, "walk", side_effect=broken_walk):
            with self.assertRaisesRegex(PermissionError, "cannot enumerate"):
                netplay_scene.asset_digest(self.root)

    def test_test_characters_never_retain_disk_save_authority(self):
        original = {"level": "G1", "party": [{"player": 3, "slot": 2, "color": "BLU"}]}
        saved = copy.deepcopy(original)
        host = netplay_scene.test_scenario(original, False)
        guest = netplay_scene.test_scenario(original, True)
        self.assertEqual(original, saved)
        for selection in (host, guest):
            self.assertEqual(selection["party"][0]["player"], 0)
            self.assertNotIn("slot", selection["party"][0])
        self.assertNotEqual(host["party"][0]["color"], guest["party"][0]["color"])
        for invalid in ({}, {"party": []}, {"party": [{}, {}]},
                        {"screen": "ending", "party": [{}]}):
            with self.assertRaises(ValueError):
                netplay_scene.test_scenario(invalid, False)

    def test_a_second_host_character_is_distinct_while_the_guest_stays_single(self):
        original = {"party": [{"player": 2, "slot": 4, "class": "KNI", "color": "GRE",
                               "gold": 900, "keys": 3, "potions": [1, 2]}]}
        saved = copy.deepcopy(original)
        host = netplay_scene.test_scenario(original, False, 2)
        guest = netplay_scene.test_scenario(original, True, 2)
        self.assertEqual(original, saved)
        self.assertEqual(len(guest["party"]), 1)
        self.assertEqual(guest["party"][0]["player"], 0)
        first, second = host["party"]
        self.assertEqual((first["player"], second["player"]), (0, 1))
        self.assertEqual((first["name"], second["name"]), ("HOST", "HOST2"))
        self.assertNotEqual(first["class"], second["class"])
        colors = {first["color"], second["color"], guest["party"][0]["color"]}
        self.assertEqual(len(colors), 3)
        for member in (first, second):
            self.assertNotIn("slot", member)
            self.assertEqual((member["gold"], member["keys"], member["potions"]), (900, 3, [1, 2]))
        self.assertEqual(netplay_scene.test_scenario(original, False, 1)["party"], [first])
        for blue in ({"party": [{"color": "blu", "class": "wiz"}]}, {"party": [{}]}):
            pair = netplay_scene.test_scenario(blue, False, 2)["party"]
            invited = netplay_scene.test_scenario(blue, True, 2)["party"][0]
            self.assertEqual(len({pair[0].get("color", "YEL").upper(), pair[1]["color"],
                                  invited["color"]}), 3)
            self.assertNotEqual(pair[0].get("class", "WAR").upper(), pair[1]["class"])
        for players in (0, 3):
            with self.assertRaises(ValueError):
                netplay_scene.test_scenario(original, False, players)

    def test_two_host_players_split_the_first_controller_and_the_keyboard(self):
        defaults = json.loads((netplay_scene.ROOT / "data/config.json").read_text(encoding="utf-8"))
        host = netplay_scene.test_config(defaults, False, 60, host_players=2)["controls"]["players"]
        self.assertEqual([player["device"] for player in host], ["", "keyboard", "none", "none"])
        self.assertTrue(host[0]["rumble"])
        self.assertFalse(host[1]["rumble"])
        guest = netplay_scene.test_config(defaults, True, 60, host_players=2)["controls"]["players"]
        self.assertEqual([player["device"] for player in guest],
                         ["keyboard", "none", "none", "none"])

    def test_test_characters_save_only_inside_the_test_folder(self):
        defaults = json.loads((netplay_scene.ROOT / "data/config.json").read_text(encoding="utf-8"))
        saves = (self.root / "host" / "saves").as_posix()
        config = netplay_scene.test_config(defaults, False, 60, saves=saves)
        self.assertEqual(config["save"]["directory"], saves)
        self.assertEqual(defaults["save"]["directory"], "")
        self.assertEqual(netplay_scene.test_config(defaults, False, 60)["save"],
                         defaults["save"])

    def test_tower_shop_scenario_brings_shoppers_with_gold_and_goods_into_the_base_tower(self):
        source = json.loads(
            (netplay_scene.ROOT / "tests/scenarios/netplay-tower-shop.json").read_text())
        host = netplay_scene.test_scenario(source, False, 2)
        guest = netplay_scene.test_scenario(source, True, 2)
        for selection in (host, guest):
            self.assertEqual(selection.get("screen", "tower"), "tower")
            self.assertNotIn("level", selection)
            self.assertFalse(selection["welcome"])
            for member in selection["party"]:
                self.assertGreaterEqual(member["gold"], 5 * 1000)
                self.assertGreater(member["keys"], 0)
                self.assertTrue(all(1 <= kind <= 4 for kind in member["potions"]))
                self.assertTrue(member["powerups"])
                self.assertTrue(all(not powerup["active"] for powerup in member["powerups"]))
        self.assertEqual(len(host["party"]), 2)
        self.assertEqual(len(guest["party"]), 1)

    def test_host_players_option_reaches_the_run_and_is_bounded(self):
        build = self.root / "build"
        (build / "bin").mkdir(parents=True)
        executable = "gauntlet.exe" if sys.platform == "win32" else "gauntlet"
        (build / "bin" / executable).write_bytes(b"")
        arguments = ["--scenario", "netplay-tower-shop", "--build-dir", str(build),
                     "--assets", str(self.root)]
        with mock.patch.object(netplay_scene, "asset_digest", return_value="digest"), \
                mock.patch.object(netplay_scene, "run") as run, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(netplay_scene.main(arguments + ["--host-players", "2"]), 0)
            self.assertEqual(run.call_args.args[-1], 2)
            self.assertEqual(netplay_scene.main(arguments), 0)
            self.assertEqual(run.call_args.args[-1], 1)
            self.assertEqual(netplay_scene.main(arguments + ["--join-after", "2.5", "--guests", "3"]), 0)
            self.assertEqual(run.call_args.kwargs, {"join_after": 2.5, "guests": 3})
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                netplay_scene.main(arguments + ["--host-players", "3"])

    def play_until_both_windows_close(self, directory, source, host_players):
        windows = []

        def open_window(command, **options):
            windows.append(LoadedWindow(command, **options))
            return windows[-1]

        def close_windows(seconds):
            for window in windows:
                window.close()

        with mock.patch.object(netplay_scene.subprocess, "Popen", side_effect=open_window), \
                mock.patch.object(netplay_scene.time, "sleep", side_effect=close_windows), \
                contextlib.redirect_stdout(io.StringIO()):
            netplay_scene.run(self.root / "gauntlet", self.root, directory, source, "digest",
                              60, 0, False, host_players=host_players)
        return windows

    def test_each_window_is_given_its_own_seats_devices_and_saves(self):
        source = json.loads(
            (netplay_scene.ROOT / "tests/scenarios/netplay-tower-shop.json").read_text())
        guest_devices = ["keyboard", "none", "none", "none"]
        host_devices = {1: ["", "none", "none", "none"], 2: ["", "keyboard", "none", "none"]}
        for host_players, devices in host_devices.items():
            with self.subTest(host_players=host_players):
                directory = self.root / f"scene-{host_players}"
                directory.mkdir()
                host, guest = self.play_until_both_windows_close(directory, source, host_players)
                self.assertEqual(guest.argument("--netplay-room"),
                                 host.argument("--netplay-invite"))
                self.assertFalse(pathlib.Path(host.argument("--netplay-invite")).exists())
                expected = {"host": (host, devices, list(range(host_players))),
                            "guest": (guest, guest_devices, [0])}
                for role, (window, seated_devices, seated_players) in expected.items():
                    own = directory / role
                    data = pathlib.Path(window.argument("--data"))
                    selection = pathlib.Path(window.argument("--scenario"))
                    self.assertEqual((data.parent, selection.parent), (own, own))
                    config = json.loads((data / "config.json").read_text(encoding="utf-8"))
                    party = json.loads(selection.read_text(encoding="utf-8"))["party"]
                    players = config["controls"]["players"]
                    self.assertEqual([player["device"] for player in players], seated_devices)
                    self.assertEqual([member["player"] for member in party], seated_players)
                    self.assertEqual(config["save"]["directory"], (own / "saves").as_posix())

    def watch_windows(self, plan, **settings):
        windows = {}
        clock = WindowClock(windows, plan)

        def open_window(command, **options):
            window = LoadedWindow(command, **options)
            windows[window.role] = window
            return window

        directory = self.root / f"scene-{len(list(self.root.iterdir()))}"
        directory.mkdir()
        source = json.loads(
            (netplay_scene.ROOT / "tests/scenarios/netplay-tower-shop.json").read_text())
        printed = io.StringIO()
        error = None
        with mock.patch.object(netplay_scene.subprocess, "Popen", side_effect=open_window), \
                mock.patch.object(netplay_scene.time, "monotonic", side_effect=clock.monotonic), \
                mock.patch.object(netplay_scene.time, "sleep", side_effect=clock.sleep), \
                contextlib.redirect_stdout(printed):
            try:
                netplay_scene.run(self.root / "gauntlet", self.root, directory, source, "digest",
                                  60, 0, False, host_players=2, **settings)
            except RuntimeError as raised:
                error = raised
        return windows, clock.now, printed.getvalue(), error

    def test_delayed_launch_accepts_mid_level_regroup_only_after_new_progress(self):
        def regroup(windows):
            for peer, window in enumerate(windows.values(), start=1):
                window.report(f"Native online regroup: {TOWER_STAGE} (epoch 2, peer {peer})")
            windows["host"].report("Native online progress: epoch 2 tick 1 (host)")
            self.assertFalse(netplay_scene.ready_group(
                [netplay_scene.log_text(pathlib.Path(window.stdout.name))
                 for window in windows.values()], TOWER_STAGE, 1))

        plan = [(3, regroup),
                (4, lambda windows: windows["guest"].report(
                    "Native online progress: epoch 2 tick 1 (guest)")),
                (5, lambda windows: windows["guest"].close()),
                (6, lambda windows: windows["host"].close())]
        _, elapsed, output, error = self.watch_windows(plan, join_after=2)
        self.assertIsNone(error)
        self.assertIn("Guests are catching up", output)
        self.assertIn("All native scenes are advancing", output)
        self.assertGreaterEqual(elapsed, 6)

    def test_delayed_launch_accepts_travel_during_admission(self):
        def travel(windows):
            for i, window in enumerate(windows.values(), start=1):
                window.report(f"Native online stage loaded: G1 (epoch 2, peer {i})")
                window.report(f"Native online progress: epoch 2 tick 1 ({window.role})")

        plan = [(1.9, lambda windows: self.assertEqual(set(windows), {"host"})),
                (2.1, lambda windows: self.assertEqual(set(windows), {"host", "guest"})),
                (110, travel),
                (111, lambda windows: windows["guest"].close()),
                (112, lambda windows: windows["host"].close())]
        windows, elapsed, output, error = self.watch_windows(plan, join_after=2)
        self.assertIsNone(error)
        self.assertIn("--netplay-dropin", windows["host"].command)
        self.assertNotIn("--netplay-dropin", windows["guest"].command)
        self.assertIn("All native scenes are advancing", output)
        self.assertGreaterEqual(elapsed, 112)

    def test_delayed_launch_cleans_up_if_the_solo_host_crashes(self):
        plan = [(1, lambda windows: windows["host"].close(CRASHED))]
        windows, _, _, error = self.watch_windows(plan, join_after=5)
        self.assertEqual(set(windows), {"host"})
        self.assertIsInstance(error, RuntimeError)
        self.assertFalse(pathlib.Path(windows["host"].argument("--netplay-invite")).exists())

    def test_drop_in_requires_every_window_in_a_new_epoch(self):
        def active(epoch, peer):
            role = "host" if peer == 1 else "guest"
            return (f"Native online stage loaded: G1 (epoch {epoch}, peer {peer})\n"
                    f"Native online progress: epoch {epoch} tick 1 ({role})")

        group = [active(2, peer) for peer in range(1, 5)]
        self.assertFalse(netplay_scene.ready_group(group, "", 2))
        self.assertFalse(netplay_scene.ready_group(group[:3] + [active(1, 4)], "", 1))
        self.assertFalse(netplay_scene.ready_group(group[:3] + [active(2, 2)], "", 1))
        self.assertFalse(netplay_scene.ready_group(group, "D2", 1))
        self.assertTrue(netplay_scene.ready_group(group, "G1", 1))

    def test_delayed_guest_slots_are_bounded_and_distinct(self):
        for late in (-1, float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                netplay_scene.validate_launch(1, 1, late)
        for hosts, guests, delay in ((1, 2, None), (2, 3, 0), (1, 0, None)):
            with self.assertRaises(ValueError):
                netplay_scene.validate_launch(hosts, guests, delay)
        for hosts in (1, 2):
            for color in netplay_scene.COLOR_CODES:
                scenario = {"party": [{"color": color}]}
                members = netplay_scene.test_scenario(scenario, False, hosts)["party"]
                for number in range(1, 5 - hosts):
                    members += netplay_scene.test_scenario(scenario, True, hosts, number)["party"]
                self.assertEqual(len({row["color"] for row in members}), 4)
                self.assertEqual(len({row["name"] for row in members}), 4)

    def test_a_window_left_by_its_player_lets_the_other_play_on_until_closed(self):
        closes = {"guest": [(1.0, lambda windows: windows["guest"].close()),
                            (30.0, lambda windows: windows["host"].close())],
                  "host": [(1.0, lambda windows: windows["guest"].report(ROOM_CLOSED)),
                           (2.0, lambda windows: windows["host"].close()),
                           (20.0, lambda windows: windows["guest"].close())]}
        for leaver, plan in closes.items():
            with self.subTest(leaver=leaver):
                windows, watched, printed, error = self.watch_windows(plan)
                self.assertIsNone(error)
                self.assertGreaterEqual(watched, plan[-1][0])
                self.assertEqual({window.returncode for window in windows.values()}, {0})
                self.assertFalse(any(window.terminated for window in windows.values()))
                self.assertIn(f"The {leaver} left the game.", printed)

    def test_a_failure_nobody_left_for_still_fails_and_closes_both_windows(self):
        grace = netplay_scene.LEAVE_GRACE_SECONDS
        reported = (1.0, lambda windows: windows["guest"].report(DESYNCED))
        for plan in ([reported], [reported, (3.0, lambda windows: windows["guest"].close())]):
            with self.subTest(steps=len(plan)):
                windows, watched, printed, error = self.watch_windows(plan)
                self.assertIsInstance(error, RuntimeError)
                self.assertIn(str(pathlib.Path("guest") / "game.log"), str(error))
                self.assertGreaterEqual(watched, 1.0 + grace)
                self.assertTrue(windows["host"].terminated)
                self.assertNotIn("left the game", printed)

    def test_a_crashed_window_is_not_taken_for_one_that_left(self):
        plans = {"leaver": [(1.0, lambda windows: windows["guest"].close(CRASHED))],
                 "survivor": [(1.0, lambda windows: windows["guest"].close()),
                              (10.0, lambda windows: windows["host"].close(CRASHED))],
                 "during the grace": [(1.0, lambda windows: windows["guest"].report(ROOM_CLOSED)),
                                      (2.0, lambda windows: windows["host"].close(CRASHED))]}
        for crash, plan in plans.items():
            with self.subTest(crash=crash):
                windows, watched, printed, error = self.watch_windows(plan)
                self.assertIsInstance(error, RuntimeError)
                self.assertIn(f"Game exited with {CRASHED}", str(error))
                self.assertEqual(sorted(window.returncode for window in windows.values()),
                                 sorted([CRASHED, 0 if crash == "survivor" else TERMINATED]))

    def test_default_scenario_carries_valid_native_potion_types(self):
        source = json.loads((netplay_scene.ROOT / "tests/scenarios/netplay-g1.json").read_text())
        for guest in (False, True):
            selection = netplay_scene.test_scenario(source, guest)
            player = selection["party"][0]
            self.assertEqual(player["level"], 60)
            self.assertEqual(len(player["potions"]), 9)
            self.assertTrue(all(1 <= kind <= 4 for kind in player["potions"]))

    def test_two_windows_have_safe_isolated_display_and_device_defaults(self):
        defaults = json.loads((netplay_scene.ROOT / "data/config.json").read_text(encoding="utf-8"))
        original = copy.deepcopy(defaults)
        for guest in (False, True):
            config = netplay_scene.test_config(defaults, guest, 30)
            self.assertTrue(config["display"]["vsync"])
            self.assertEqual(config["display"]["windowMode"], "windowed")
            self.assertEqual(config["timing"]["tickRate"], 60)
            self.assertEqual(config["timing"]["gameplayFrameRate"], 30)
            self.assertEqual(config["display"]["maxFrameRate"], 30)
            self.assertEqual(config["audio"], defaults["audio"])
            self.assertEqual(config["controls"]["players"][0]["device"], "keyboard" if guest else "")
            self.assertTrue(all(p["device"] == "none" for p in config["controls"]["players"][1:]))
        self.assertEqual(defaults, original)

    def test_mixed_video_changes_only_guest_presentation_not_session_timing(self):
        defaults = json.loads((netplay_scene.ROOT / "data/config.json").read_text(encoding="utf-8"))
        host = netplay_scene.test_config(defaults, False, 30, True)
        guest = netplay_scene.test_config(defaults, True, 30, True)
        self.assertEqual(host, netplay_scene.test_config(defaults, False, 30))
        self.assertEqual(host["timing"]["tickRate"], 60)
        self.assertEqual(guest["timing"]["tickRate"], 60)
        self.assertEqual(host["timing"]["gameplayFrameRate"], 30)
        self.assertEqual(guest["timing"]["gameplayFrameRate"], 60)
        self.assertEqual(guest["display"]["maxFrameRate"], 60)
        self.assertEqual(guest["display"]["sampleCount"], 4)
        self.assertEqual(guest["display"]["windowWidth"], 960)
        self.assertEqual(guest["display"]["windowHeight"], 540)
        self.assertEqual(guest["camera"]["horizontalFovDegrees"], 80)
        for effect in ("bloom", "ambientOcclusion", "depthOfField"):
            self.assertTrue(guest["display"][effect])
            self.assertFalse(host["display"][effect])

    def test_requested_frame_cap_controls_gameplay_and_menu_not_simulation(self):
        defaults = json.loads((netplay_scene.ROOT / "data/config.json").read_text(encoding="utf-8"))
        for fps in (30, 60):
            for guest in (False, True):
                with self.subTest(fps=fps, guest=guest):
                    config = netplay_scene.test_config(defaults, guest, fps)
                    self.assertEqual(config["timing"]["tickRate"], 60)
                    self.assertEqual(config["timing"]["gameplayFrameRate"], fps)
                    self.assertEqual(config["display"]["maxFrameRate"], fps)

    def test_runtime_errors_and_crashes_are_not_successful_visual_checks(self):
        log = self.root / "game.log"
        child = mock.Mock()
        child.poll.return_value = None
        log.write_text("still loading", encoding="utf-8")
        self.assertFalse(netplay_scene.playing(netplay_scene.healthy(child, log)))
        for line in ("ERROR ASSERTION FAILED", "Connection failed (3)", "Online scene stopped (1)"):
            log.write_text(line, encoding="utf-8")
            with self.assertRaises(RuntimeError):
                netplay_scene.healthy(child, log)
        log.write_text("Native online stage loaded: L1 (epoch 2, peer 1)\n"
                       "Native online progress: epoch 2 tick 300 (host)\n", encoding="utf-8")
        child.poll.return_value = 1
        with self.assertRaises(RuntimeError):
            netplay_scene.healthy(child, log)

    def test_expected_level_requires_its_own_completed_loading_barrier(self):
        first = ("Native online stage loaded: L1 (epoch 2, peer 1)\n"
                 "Native online progress: epoch 2 tick 300 (host)\n")
        self.assertTrue(netplay_scene.playing(first))
        self.assertTrue(netplay_scene.playing(first, "L1"))
        self.assertFalse(netplay_scene.playing(first, "G1"))
        pending = first + "Native online stage loaded: G1 (epoch 3, peer 1)\n"
        self.assertFalse(netplay_scene.playing(pending, "G1"))
        started = pending + "Native online progress: epoch 3 tick 0 (host)\n"
        self.assertFalse(netplay_scene.playing(started, "G1"))
        final = started + "Native online progress: epoch 3 tick 1 (host)\n"
        self.assertTrue(netplay_scene.playing(final, "G1"))
        self.assertFalse(netplay_scene.playing(final, "L1"))

    def test_smoke_test_requires_completed_native_ticks_in_the_loaded_stage(self):
        first = ("Native online stage loaded: L1 (epoch 2, peer 1)\n"
                 "Native online progress: epoch 2 tick 600 (host)\n")
        self.assertEqual(netplay_scene.progress(first), (2, 600))
        pending = first + "Native online stage loaded: G1 (epoch 3, peer 1)\n"
        self.assertIsNone(netplay_scene.progress(pending))
        self.assertIsNone(netplay_scene.progress(
            pending + "Native online progress: epoch 2 tick 900 (host)\n"))
        started = pending + "Native online progress: epoch 3 tick 0 (host)\n"
        self.assertEqual(netplay_scene.progress(started), (3, 0))
        final = started + "Native online progress: epoch 3 tick 300 (host)\n"
        self.assertEqual(netplay_scene.progress(final), (3, 300))
        self.assertTrue(netplay_scene.advancing((3, 0), netplay_scene.progress(final)))
        for original, latest in ((None, (3, 300)), ((3, 0), None), ((3, 300), (3, 300)),
                                 ((3, 300), (2, 600)), ((3, 300), (3, 100)),
                                 ((3, 300), (4, 0))):
            self.assertFalse(netplay_scene.advancing(original, latest))

    def test_old_replica_progress_does_not_satisfy_native_admission(self):
        old = ("Online stage loaded: G1 (epoch 3, host)\n"
               "Online scene test - Start pauses\n"
               "Online checkpoint progress: epoch 3 tick 600 (host)\n")
        self.assertIsNone(netplay_scene.stage(old))
        self.assertIsNone(netplay_scene.progress(old))
        self.assertFalse(netplay_scene.playing(old))
        self.assertFalse(netplay_scene.playing(
            "Native online stage loaded: G1 (epoch 3, peer 1)\n" + old))

    def test_startup_requires_both_native_peers_in_the_same_loaded_epoch(self):
        host = ("Native online stage loaded: G1 (epoch 3, peer 1)\n"
                "Native online progress: epoch 3 tick 300 (host)\n")
        guest = ("Native online stage loaded: G1 (epoch 3, peer 2)\n"
                 "Native online progress: epoch 3 tick 297 (guest)\n")
        self.assertTrue(netplay_scene.ready_pair([host, guest], "G1"))
        self.assertFalse(netplay_scene.ready_pair([host], "G1"))
        self.assertFalse(netplay_scene.ready_pair([host, guest], "L1"))
        for changed in (guest.replace("G1", "L1"), guest.replace("epoch 3", "epoch 4"),
                        guest.replace("tick 297", "tick 0")):
            self.assertFalse(netplay_scene.ready_pair([host, changed]))
        for changed in (guest.replace("epoch 3", "epoch 0"), ""):
            self.assertIsNone(netplay_scene.stage(changed))
            self.assertFalse(netplay_scene.ready_pair([host, changed]))


if __name__ == "__main__":
    unittest.main()
