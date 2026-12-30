"""The layering check finds every include that climbs the module order, and only those."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts" / "checks"))
import layering

STORE_FOLDER = "src/engine/addons/store"
STORE_REACH = {"engine/addons", "engine/core", "engine/io", "engine/platform"}
PLAY_FOLDER = "src/game/addons/play"


def tree(root: pathlib.Path, files: dict[str, str]) -> None:
    for relative, content in files.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")


def run(*argv: str) -> tuple[int, str, str]:
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = layering.main(list(argv))
    return code, out.getvalue(), err.getvalue()


def reach_of(root: pathlib.Path, folder: str) -> set[str]:
    reached = set()
    for path in (root / folder).rglob("*"):
        if path.suffix in layering.SOURCE_SUFFIXES:
            found = map(layering.INCLUDE.match, path.read_text(encoding="utf-8").splitlines())
            reached |= {f"{match.group(1)}/{match.group(2)}" for match in found if match}
    return reached


class RuleTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def found(self, files: dict[str, str]) -> set[str]:
        tree(self.root, files)
        return layering.scan(self.root)

    def test_engine_includes_only_its_own_lower_modules(self):
        self.assertEqual(self.found({
            "src/engine/io/File.cpp": '#include "engine/core/Types.h"\n#include "engine/platform/Window.h"\n',
            "src/engine/render/Mesh.h": '#include "engine/render/Vertex.h"\n#include "formats/WorldFile.h"\n',
        }), {"src/engine/io/File.cpp -> engine/platform"})

    def test_neither_engine_nor_readers_include_the_game_or_an_expansion(self):
        self.assertEqual(self.found({
            "src/engine/app/Application.cpp": '#include "game/app/Gauntlet.h"\n',
            "src/formats/WorldFile.cpp": '#include "expansions/n64/formats/Map.h"\n',
        }), {"src/engine/app/Application.cpp -> game/app",
             "src/formats/WorldFile.cpp -> expansions/n64"})

    def test_readers_reach_only_the_engine_value_layers(self):
        self.assertEqual(self.found({
            "src/formats/SoundBank.cpp": ('#include "engine/core/Types.h"\n'
                                          '#include "engine/io/ByteReader.h"\n'
                                          '#include "engine/audio/AudioDevice.h"\n'),
        }), {"src/formats/SoundBank.cpp -> engine/audio"})

    def test_game_modules_include_only_lower_ones_and_never_an_expansion(self):
        self.assertEqual(self.found({
            "src/game/level/Chests.cpp": ('#include "engine/world/WorldScene.h"\n'
                                          '#include "game/level/LevelWorld.h"\n'
                                          '#include "game/characters/Inventory.h"\n'
                                          '#include "game/party/PlayerRuntime.h"\n'),
            "src/game/app/Gauntlet.cpp": ('#include "game/scenes/PlayScene.h"\n'
                                          '#include "expansions/shared/scenes/LegendsLevel.h"\n'),
        }), {"src/game/level/Chests.cpp -> game/party",
             "src/game/app/Gauntlet.cpp -> expansions/shared"})

    def test_widgets_lie_under_every_screen_and_online_over_the_scenes(self):
        self.assertEqual(self.found({
            "src/game/hud/PartyHud.cpp": '#include "game/widgets/MenuFont.h"\n',
            "src/game/widgets/OptionMenu.cpp": '#include "game/menu/PauseMenu.h"\n',
            "src/game/menu/PauseMenu.h": '#include "game/context/GameServices.h"\n',
            "src/game/context/GameServices.h": '#include "game/scenes/PlayScene.h"\n',
            "src/game/online/NativeOnlinePlay.cpp": '#include "game/scenes/PlayScene.h"\n',
            "src/game/netplay/MatchSession.cpp": '#include "game/online/NativePlaySetup.h"\n',
        }), {"src/game/widgets/OptionMenu.cpp -> game/menu",
             "src/game/context/GameServices.h -> game/scenes",
             "src/game/netplay/MatchSession.cpp -> game/online"})

    def test_the_hud_lies_over_the_party_and_under_what_reports_through_it(self):
        self.assertEqual(self.found({
            "src/game/enemies/LevelOpponents.cpp": '#include "game/hud/LevelMessages.h"\n',
            "src/game/tower/TowerWelcome.h": '#include "game/hud/LevelMessages.h"\n',
            "src/game/hud/PartyHud.h": '#include "game/party/PlayerRuntime.h"\n',
            "src/game/hud/BossMeter.h": '#include "game/critters/CritterData.h"\n',
        }), {"src/game/hud/BossMeter.h -> game/critters"})

    def test_the_engines_add_on_module_lies_over_assets_and_under_the_interface(self):
        self.assertEqual(self.found({
            "src/engine/addons/package/PackageLimits.h": (
                '#include "engine/io/checked/CheckedBytesProxy.h"\n'
                '#include "engine/assets/ShopCatalog.h"\n'
                '#include "engine/ui/SystemFont.h"\n'),
            "src/engine/assets/ShopCatalog.cpp": '#include "engine/addons/Finding.h"\n',
            "src/engine/world/WorldScene.cpp": '#include "engine/addons/Finding.h"\n',
            "src/formats/WorldFile.cpp": '#include "engine/addons/Finding.h"\n',
        }), {"src/engine/addons/package/PackageLimits.h -> engine/ui",
             "src/engine/assets/ShopCatalog.cpp -> engine/addons",
             "src/formats/WorldFile.cpp -> engine/addons"})

    def test_the_games_add_on_module_lies_over_the_console_and_under_the_scenes(self):
        self.assertEqual(self.found({
            "src/game/addons/catalog/AddonKindCatalogFactory.cpp": (
                '#include "game/enemies/EnemyKinds.h"\n'
                '#include "game/console/DevConsole.h"\n'
                '#include "engine/addons/package/PackageKind.h"\n'
                '#include "game/scenes/PlayScene.h"\n'),
            "src/game/console/DevConsole.cpp": '#include "game/addons/AddonVerbFacade.h"\n',
            "src/game/scenes/PlayScene.cpp": '#include "game/addons/AddonVerbFacade.h"\n',
            "src/game/app/Gauntlet.cpp": '#include "game/addons/AddonVerbFacade.h"\n',
        }), {"src/game/addons/catalog/AddonKindCatalogFactory.cpp -> game/scenes",
             "src/game/console/DevConsole.cpp -> game/addons"})

    def test_the_menus_page_of_add_ons_reads_the_engines_store_and_not_the_games_add_on_module(self):
        self.assertEqual(self.found({
            "src/game/menu/addons/AddonPageRowBuilder.cpp": (
                '#include "engine/addons/store/MountedAddonList.h"\n'
                '#include "game/addons/AddonVerbFacade.h"\n'),
        }), {"src/game/menu/addons/AddonPageRowBuilder.cpp -> game/addons"})

    def test_the_reach_of_a_folder_is_every_module_that_its_files_include(self):
        tree(self.root, {
            "src/engine/addons/store/StoreIndex.h": '#include "engine/render/Image.h"\n',
            "src/engine/addons/store/deep/StoreLock.cpp": ('#include <vector>\n'
                                                           '#include "engine/addons/Finding.h"\n'
                                                           '#include "game/app/Gauntlet.h"\n'),
            "src/engine/addons/Finding.h": '#include "engine/core/Types.h"\n',
        })
        self.assertEqual(reach_of(self.root, STORE_FOLDER),
                         {"engine/addons", "engine/render", "game/app"})

    def test_a_mod_builds_on_the_engine_and_the_game_alone(self):
        self.assertEqual(self.found({
            "src/mods/rage/RageMode.cpp": ('#include "mods/rage/RageMode.h"\n'
                                           '#include "engine/render/RenderDevice.h"\n'
                                           '#include "game/scenes/PlayScene.h"\n'
                                           '#include "mods/calm/CalmMode.h"\n'
                                           '#include "expansions/n64/level/Map.h"\n'),
            "src/game/scenes/PlayScene.cpp": '#include "mods/rage/RageMode.h"\n',
            "src/engine/app/Application.cpp": '#include "mods/rage/RageMode.h"\n',
        }), {"src/mods/rage/RageMode.cpp -> mods/calm",
             "src/mods/rage/RageMode.cpp -> expansions/n64",
             "src/game/scenes/PlayScene.cpp -> mods/rage",
             "src/engine/app/Application.cpp -> mods/rage"})

    def test_neither_platform_expansion_includes_the_other(self):
        self.assertEqual(self.found({
            "src/expansions/n64/scenes/Level.cpp": ('#include "expansions/shared/scenes/Level.h"\n'
                                                    '#include "expansions/n64/level/Gates.h"\n'
                                                    '#include "expansions/dreamcast/level/Gates.h"\n'),
            "src/expansions/dreamcast/level/Gates.h": ('#include "expansions/shared/level/Gates.h"\n'
                                                       '#include "expansions/n64/level/Gates.h"\n'
                                                       '#include "game/level/ItemFigure.h"\n'),
            "src/expansions/shared/scenes/Level.h": ('#include "expansions/n64/level/Gates.h"\n'
                                                     '#include "expansions/dreamcast/level/Gates.h"\n'),
        }), {"src/expansions/n64/scenes/Level.cpp -> expansions/dreamcast",
             "src/expansions/dreamcast/level/Gates.h -> expansions/n64"})

    def test_platform_tests_keep_the_same_boundary(self):
        self.assertEqual(self.found({
            "tests/expansions/n64/level/GatesTests.cpp": (
                '#include "expansions/n64/level/Gates.h"\n'
                '#include "expansions/dreamcast/level/Gates.h"\n'
                '#include "game/app/Gauntlet.h"\n'),
            "tests/expansions/dreamcast/level/GatesTests.cpp": (
                '#include "expansions/shared/level/Gates.h"\n'
                '#include "FakeRenderDevice.h"\n'),
            "tests/expansions/shared/level/GatesTests.cpp": (
                '#include "expansions/n64/level/Gates.h"\n'
                '#include "expansions/dreamcast/level/Gates.h"\n'),
            "tests/expansions/IsolationTests.cpp": '#include "expansions/n64/audio/Bank.h"\n',
            "tests/game/app/RosterTests.cpp": '#include "expansions/dreamcast/level/Gates.h"\n',
        }), {"tests/expansions/n64/level/GatesTests.cpp -> expansions/dreamcast"})

    def test_expansions_top_level_files_and_unknown_modules_are_not_judged(self):
        self.assertEqual(self.found({
            "src/expansions/n64/level/Map.cpp": '#include "game/app/Gauntlet.h"\n',
            "src/game/main.cpp": '#include "game/app/Gauntlet.h"\n',
            "src/game/sandbox/Try.cpp": '#include "game/app/Gauntlet.h"\n',
        }), set())

    def test_commented_and_angled_includes_do_not_count(self):
        self.assertEqual(self.found({
            "src/game/config/GameConfig.cpp": ('// #include "game/app/Gauntlet.h"\n'
                                               '#include <game/app/Gauntlet.h>\n'),
        }), set())


class BaselineTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.directory.name)
        self.baseline = self.root / "baseline.txt"
        tree(self.root, {
            "src/game/level/Chests.cpp": '#include "game/party/PlayerRuntime.h"\n',
            "src/game/hud/PartyHud.cpp": '#include "game/menu/PauseMenu.h"\n',
        })

    def tearDown(self):
        self.directory.cleanup()

    def check(self, *extra: str) -> tuple[int, str, str]:
        return run("--root", str(self.root), "--baseline", str(self.baseline), *extra)

    def test_an_unlisted_break_fails(self):
        self.baseline.write_text("src/game/level/Chests.cpp -> game/party\n", encoding="utf-8")
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("new break src/game/hud/PartyHud.cpp -> game/menu", err)

    def test_listed_breaks_pass_and_comments_are_ignored(self):
        self.baseline.write_text("# header\n\nsrc/game/level/Chests.cpp -> game/party  # why\n"
                                 "src/game/hud/PartyHud.cpp -> game/menu\n", encoding="utf-8")
        self.assertEqual(self.check()[0], 0)

    def test_a_fixed_break_is_reported_and_tighten_drops_only_it(self):
        self.baseline.write_text("src/game/level/Chests.cpp -> game/party\n"
                                 "src/game/hud/PartyHud.cpp -> game/menu\n"
                                 "src/game/level/Traps.cpp -> game/party\n", encoding="utf-8")
        code, out, _ = self.check()
        self.assertEqual(code, 0)
        self.assertIn("drop from the baseline: src/game/level/Traps.cpp -> game/party", out)
        self.assertEqual(self.check("--tighten")[0], 0)
        self.assertEqual(layering.read_baseline(self.baseline), {
            "src/game/level/Chests.cpp -> game/party", "src/game/hud/PartyHud.cpp -> game/menu"})

    def test_tighten_never_adds_a_new_break(self):
        self.baseline.write_text("src/game/level/Chests.cpp -> game/party\n"
                                 "src/game/level/Traps.cpp -> game/party\n", encoding="utf-8")
        self.assertEqual(self.check("--tighten")[0], 1)
        self.assertEqual(layering.read_baseline(self.baseline),
                         {"src/game/level/Chests.cpp -> game/party"})


class RepositoryTests(unittest.TestCase):
    def test_the_tree_adds_no_break_to_the_baseline(self):
        code, _, err = run("--root", str(REPO))
        self.assertEqual(code, 0, err)

    def test_the_add_on_store_uses_the_value_and_file_modules_and_its_own_alone(self):
        reached = reach_of(REPO, STORE_FOLDER)
        self.assertIn("engine/addons", reached)
        self.assertEqual(reached - STORE_REACH, set())

    def test_the_rules_of_add_ons_in_play_use_the_engine_and_the_games_add_on_module_alone(self):
        outside_the_engine = {module for module in reach_of(REPO, PLAY_FOLDER)
                              if not module.startswith("engine/")}
        self.assertEqual(outside_the_engine, {"game/addons"})


if __name__ == "__main__":
    unittest.main()
