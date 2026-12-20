#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/math/PortableMath.h"
#include "engine/ui/Canvas.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Font.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/formats/LegendsN64Tower.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/menu/LegendsDialogue.h"
#include "expansions/n64/scenes/LegendsSumnerText.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/party/PartyTeleport.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/tower/TowerGateways.h"

namespace {
using namespace gdl;
using namespace gdl::game;

std::string words(std::string_view value) {
    std::istringstream input{std::string{value}};
    std::string result;
    std::string word;
    while (input >> word) {
        if (!result.empty()) {
            result += ' ';
        }
        result += word;
    }
    return result;
}

struct SumnerScene {
    std::filesystem::path root = test::dataDirectory().parent_path() / "assets/n64/extracted";
    std::filesystem::path directory = root / "levels/tower2";
    std::filesystem::path characters;
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsN64Tower tower;
    std::shared_ptr<LegendsLevel> level;
    LevelWorld world;
    GameConfig config;
    StringTable strings;
    AssetLocator assets;
    GameServices context;         ///< what the scene reads while it stands
    test::FixedGateways gateways; ///< what lies past Sumner's gateways, when the scene has them
    PlayScene scene;
    f32 arrivalYaw = 0; ///< a Tower return's heading at its start, before any turn

    /** The Tower settled into play, the party south of Sumner's podium. With `brought` it is
     * a Tower return as the app opens one instead: the second member comes home with those
     * pieces, their ceremony is queued before the scene opens, and the party stands at the
     * Tower's start with its native heading, as the ceremony opens the visit. With
     * `firstFallen` the first member comes home fallen, waiting outside the visit. With
     * `offline` the scene has Sumner's gateways, as offline play gives them. */
    explicit SumnerScene(std::optional<LegendsProgress> brought = std::nullopt,
                         bool firstFallen = false, bool offline = false, bool ending = false)
        : characters(test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path()),
          assets(characters) {
        if (!std::filesystem::is_regular_file(directory / "worlds.wad") ||
            !std::filesystem::is_regular_file(root / "_program/Tower.bin")) {
            SKIP("Native N64 Tower extraction is not installed");
        }
        tower = formats::decodeLegendsN64Tower(readFile(root / "_program/Tower.bin"));
        const auto objects = readFile(directory / "objects.wad");
        map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"), objects,
                                            readFile(directory / "ipr.rom"));
        const auto dynamic = std::filesystem::is_regular_file(directory / "texdyn.rom")
                                 ? readFile(directory / "texdyn.rom")
                                 : std::vector<u8>{};
        for (auto& texture : formats::decodeLegendsN64Textures(objects, dynamic)) {
            map.textures.push_back({std::move(texture.image), texture.clampU, texture.clampV,
                                    texture.hasTransparency, std::move(texture.name),
                                    texture.external, texture.width, texture.height});
        }
        auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map, 2);
        REQUIRE(adapter->isTower());
        REQUIRE(adapter->cameraConfig());
        level =
            std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory, characters);
        ClassDataSet classes;
        REQUIRE(classes.load(characters / "pdata"));
        CharacterSave save;
        save.progress().health = 500;
        save.autoAttack = false;
        CharacterSave second = save;
        second.color = 1;
        std::array party{PartyMember{0, save}, PartyMember{1, second}};
        party[0].fallen = firstFallen;
        const auto left = party;
        if (brought) {
            auto& native = party[1].save.progress().legendsProgress(LegendsPlatform::N64);
            native.runestones |= brought->runestones;
            native.shards |= brought->shards;
            native.obelisks |= brought->obelisks;
        }
        level->initializeParty(party);
        if (brought || ending) {
            REQUIRE(level->announceProgress(left, party, ending));
        }
        LegendsTraversal traversal;
        traversal.open(map, 0, save, classes.stats(save.character));
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = traversal.start()}}, map.minBounds,
            map.maxBounds);
        LevelRef ref;
        ref.realmId = -1;
        ref.realm = "Legends";
        ref.name = "n64:tower2";
        const bool loaded = world.loadImported(device, characters, ref, std::move(layout),
                                               traversal.collision(), level);
        REQUIRE(loaded);
        config.camera.compass = false;
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        context.config = &config;
        context.strings = &strings;
        context.assets = &assets;
        context.unpackedRoot = characters;
        PlayOptions options;
        options.welcome = false;
        const auto links = offline ? PlayScene::Links{.gateways = &gateways} : PlayScene::Links{};
        if (brought || ending) {
            options.position = traversal.start();
            options.yaw = arrivalYaw = traversal.actor().yaw();
            REQUIRE(scene.open(device, context, world, party, options, links));
            return; // the ceremony holds play until it hands back
        }
        // Place the test party on the real Tower floor, south of the authored
        // podium. Only the approach is shortened; all collision and movement
        // still flow through PlayScene, PartyMotion and native scenery contact.
        const auto podium = tower.residentVolumes[1].centre;
        options.position = Vec3{podium.x - PlayScene::kSpawnSpacing * .5f, 0, podium.z - 6};
        options.yaw = 0.0f;
        REQUIRE(scene.open(device, context, world, party, options, links));
        const auto entering = [&] {
            return scene.animator(0)->entering() || scene.animator(1)->entering();
        };
        REQUIRE(scene.animator(0));
        REQUIRE(scene.animator(1));
        // The native camera can finish before the ordinary player START clips.
        // PlayScene correctly holds imported callbacks until both clocks finish.
        for (u32 tick = 0;
             tick < 1800 && (scene.spawning() || !level->opponentsReady() || entering()); ++tick) {
            step();
        }
        REQUIRE_FALSE(scene.spawning());
        REQUIRE(level->opponentsReady());
        REQUIRE_FALSE(entering());
        REQUIRE_FALSE(scene.dialogue().hintMenu().active());
        REQUIRE_FALSE(scene.scroll().active());
        REQUIRE(scene.roster().size() == 2);
    }

    GDL_NON_COPYABLE_NON_MOVABLE(SumnerScene);
    ~SumnerScene() { scene.close(); }

    void step(const PlayScene::Inputs& inputs = {}, f64 seconds = 1.0 / 60) {
        REQUIRE(scene.update(seconds, inputs) == PlayOutcome::Running);
    }

    void approach() {
        REQUIRE_FALSE(scene.dialogue().hintMenu().active());
        for (u32 tick = 0; tick < 600 && !scene.dialogue().hintMenu().active(); ++tick) {
            const Vec3 delta = tower.residentVolumes[1].centre - scene.actor(1)->position();
            const f32 heading =
                std::atan2(delta.x, delta.z) - scene.cameras().simulationCamera().yaw;
            PlayScene::Inputs inputs{};
            inputs[1].move = {{std::sin(heading), std::cos(heading)}, .65f};
            step(inputs);
        }
        INFO("Visitor position " << scene.actor(1)->position().x << ", "
                                 << scene.actor(1)->position().y << ", "
                                 << scene.actor(1)->position().z);
        REQUIRE(scene.dialogue().hintMenu().active());
        CHECK_FALSE(scene.canPause(0));
        CHECK_FALSE(scene.canPause(1));
        for (u32 tick = 0; tick < 90; ++tick) {
            step();
        }
    }

    void choose(usize row, s32 seat = 1) {
        const auto area = scene.dialogue().hintMenu().topics().itemArea(row);
        PlayScene::Inputs input{};
        input[static_cast<usize>(seat)].menu.pointer =
            Vec2{area.x + area.width * .5f, area.y + area.height * .5f};
        input[static_cast<usize>(seat)].menu.pointerPressed = true;
        step(input);
    }

    std::string readPages() {
        REQUIRE(scene.scroll().active());
        std::string prose;
        auto previousPage = static_cast<usize>(-1);
        for (u32 tick = 0; tick < 1800 && scene.scroll().active(); ++tick) {
            if (!scene.scroll().burning() && scene.scroll().page() != previousPage) {
                previousPage = scene.scroll().page();
                for (const auto& line : scene.scroll().lines()) {
                    prose += line + ' ';
                }
            }
            PlayScene::Inputs input{};
            input[1].menu.select = true;
            step(input);
        }
        REQUIRE_FALSE(scene.scroll().active());
        REQUIRE_FALSE(scene.dialogue().hintMenu().active());
        return words(prose);
    }

    void checkMenuArt() {
        const auto images = formats::decodeLegendsN64Textures(readFile(root / "hud/objects.wad"));
        const auto backdrop =
            std::ranges::find(images, std::string{"TEXTSCROLL"}, &formats::LegendsN64Texture::name);
        REQUIRE(backdrop != images.end());
        const auto body = formats::LegendsN64Font::parse(readFile(root / "Font/glfm3.fnt"));
        const auto heading = formats::LegendsN64Font::parse(readFile(root / "Font/bigfont.fnt"));
        device.draws.clear();
        REQUIRE(device.beginFrame());
        scene.render(device, Mat4{1}, 640, 448);
        device.endFrame();
        const auto drawn = [&](const Image& image) -> const test::RecordedDraw* {
            const auto found = std::ranges::find_if(device.draws, [&](const auto& draw) {
                const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
                return texture && !draw.vertices.empty() && texture->width() == image.width &&
                       texture->height() == image.height && texture->pixels == image.pixels;
            });
            return found == device.draws.end() ? nullptr : &*found;
        };
        const auto* scrollDraw = drawn(backdrop->image);
        const auto* bodyDraw = drawn(body.atlas);
        const auto* headingDraw = drawn(heading.atlas);
        REQUIRE(scrollDraw);
        REQUIRE(bodyDraw);
        REQUIRE(headingDraw);
        CHECK(scrollDraw->vertices.size() == 6);
        CHECK(bodyDraw->vertices.front().color == Color::rgba(0, 132, 0));

        // The native header uses font8, not OptionMenu's font5 body painter.
        // Verify the actual visible "Sumner" glyphs, their UVs, size and colour,
        // rather than accepting an empty generic title field as sufficient. It
        // stands the scroll's ten-row margin of the N64's frame under its top,
        // its glyphs at the topic rows' one scale.
        test::FakeRenderDevice expected;
        test::FakeTexture sheet{heading.atlas.width, heading.atlas.height};
        TextPainter text;
        text.setFont(&heading.font, &sheet);
        Canvas canvas;
        canvas.begin(expected, Mat4{1});
        const auto area = scene.dialogue().hintMenu().topics().backdropArea();
        text.draw(
            canvas, -256, static_cast<s32>(area.y + 10 * LegendsN64Frame::kRow),
            strings.get(legendsN64SumnerTextKey(441)),
            {.scale = 1.5f * LegendsDialogue::kTopicGlyphScale, .color = Color::rgba(0, 0, 132)});
        canvas.end();
        REQUIRE(expected.draws.size() == 1);
        CHECK(headingDraw->vertices == expected.draws.front().vertices);
    }
};
} // namespace

TEST_CASE("Native Tower podium contact routes the complete Sumner menu to its visitor",
          "[legends][sumner-integration][imported-play][assets]") {
    SumnerScene fixture;
    const Vec3 start = fixture.scene.actor(1)->position();
    fixture.approach();
    CHECK(glm::distance(start, fixture.scene.actor(1)->position()) > 1.0f);
    const auto& menu = fixture.scene.dialogue().hintMenu().topics();
    const std::array<s32, 6> actions{0x11, 0x15, 0x2e, 0xd, 0x2f, 2};
    const std::array<u32, 6> labels{426, 430, 442, 443, 444, 445};
    REQUIRE(menu.definition().items.size() == actions.size());
    CHECK(menu.definition().title.empty()); // The distinct native title font is checked below.
    for (usize i = 0; i < actions.size(); ++i) {
        CHECK(menu.definition().items[i].code == actions[i]);
        CHECK(menu.definition().items[i].text ==
              fixture.strings.get(legendsN64SumnerTextKey(labels[i])));
    }
    fixture.checkMenuArt();

    // The first local player cannot operate the second player's native menu.
    const auto selection = menu.selection();
    fixture.choose(2, 0);
    REQUIRE(fixture.scene.dialogue().hintMenu().active());
    CHECK(menu.selection() == selection);
    PlayScene::Inputs wrong{};
    wrong[0].menu.escape = true;
    wrong[0].menu.down = true;
    wrong[0].menu.select = true;
    fixture.step(wrong);
    REQUIRE(fixture.scene.dialogue().hintMenu().active());
    CHECK(menu.selection() == selection);
    fixture.choose(2);
    CHECK_FALSE(fixture.scene.dialogue().hintMenu().active());
    CHECK(fixture.readPages() == words(fixture.strings.get(legendsN64SumnerTextKey(500))));

    fixture.approach();
    fixture.choose(0); // Native Continue: return to gameplay, not the GDL hint-page menu.
    CHECK_FALSE(fixture.scene.dialogue().hintMenu().active());
    CHECK_FALSE(fixture.scene.scroll().active());
    CHECK(fixture.scene.canPause(1));

    fixture.approach();
    fixture.choose(5); // Sixth row must not be lost to the four-topic online input encoding.
    CHECK(fixture.readPages() == words(fixture.strings.get(legendsN64SumnerHistoryKey(1))));
    fixture.approach();
    PlayScene::Inputs escape{};
    escape[1].menu.escape = true;
    fixture.step(escape);
    for (u32 tick = 0; tick < 300 && fixture.scene.dialogue().hintMenu().active(); ++tick) {
        fixture.step();
    }
    CHECK_FALSE(fixture.scene.dialogue().hintMenu().active());
    CHECK(fixture.scene.canPause(1));
}

TEST_CASE("The N64 Tower's Sumner ends his menu with the gateways, his own world greyed",
          "[legends][sumner-integration][gateways][assets]") {
    SumnerScene fixture{std::nullopt, false, true};
    fixture.approach();
    const auto& menu = fixture.scene.dialogue().hintMenu().topics();
    // His six native rows as they were, then Legacy of Legends; nothing looked for on disk yet.
    const std::array<s32, 6> actions{0x11, 0x15, 0x2e, 0xd, 0x2f, 2};
    REQUIRE(menu.definition().items.size() == actions.size() + 1);
    for (usize i = 0; i < actions.size(); ++i) {
        CHECK(menu.definition().items[i].code == actions[i]);
    }
    CHECK(menu.definition().items[6].text == "Legacy of Legends");
    CHECK(menu.definition().items[6].code == kGatewayTopic);
    CHECK(fixture.gateways.asks == 0);
    const std::vector<std::string> places{"The Dark Legacy", "Legend of What Once Was",
                                          "Legend of What Could Have Been"};
    PlayScene::Inputs escape{};
    escape[1].menu.escape = true;
    // With neither campaign usable, then each, then both: the same three places, the N64's
    // own world greyed where the party stands, the Dreamcast's as installed.
    for (const auto& [n64, dreamcast] : std::array{std::pair{false, false}, std::pair{true, false},
                                                   std::pair{false, true}, std::pair{true, true}}) {
        CAPTURE(n64, dreamcast);
        fixture.gateways.offered = {{0, "legends.n64.gateway.label", n64},
                                    {1, "legends.dreamcast.gateway.label", dreamcast}};
        fixture.choose(6);
        REQUIRE(fixture.scene.dialogue().hintMenu().reading());
        const auto& list = fixture.scene.dialogue().hintMenu().page();
        CHECK(list.definition().backdrop == "TEXTSCROLL");
        REQUIRE(list.definition().items.size() == places.size());
        for (usize i = 0; i < places.size(); ++i) {
            CHECK(list.definition().items[i].text == places[i]);
        }
        CHECK(list.definition().items[0].enabled);
        CHECK_FALSE(list.definition().items[1].enabled);
        CHECK(list.definition().items[2].enabled == dreamcast);
        // Back goes to his own menu, in his own look.
        fixture.step(escape);
        REQUIRE(fixture.scene.dialogue().hintMenu().active());
        REQUIRE_FALSE(fixture.scene.dialogue().hintMenu().reading());
        CHECK(fixture.scene.dialogue().hintMenu().topics().definition().backdrop == "TEXTSCROLL");
    }
    CHECK(fixture.gateways.asks == 4);
    // The party's own tower chosen: the menu goes, and the way home is the party's request.
    fixture.choose(6);
    const auto home = fixture.scene.dialogue().hintMenu().page().itemArea(0);
    PlayScene::Inputs click{};
    click[1].menu.pointer = Vec2{home.x + home.width * .5f, home.y + home.height * .5f};
    click[1].menu.pointerPressed = true;
    fixture.step(click);
    REQUIRE(fixture.scene.dialogue().gateway().destination());
    CHECK(*fixture.scene.dialogue().gateway().destination() == GatewayDestination{});
    CHECK_FALSE(fixture.scene.dialogue().hintMenu().active());
    CHECK_FALSE(fixture.scene.canPause(1)); // held now until the party is taken
}

TEST_CASE("Through the N64 Tower's gateways the party is teleported home or on to the Dreamcast's",
          "[legends][sumner-integration][gateways][assets]") {
    const f64 seconds = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    // The Dark Legacy, first on his list, or Legend of What Could Have Been, last.
    const usize row = GENERATE(0U, 2U);
    CAPTURE(seconds, row);
    SumnerScene fixture{std::nullopt, false, true};
    fixture.gateways.offered = {{0, "legends.n64.gateway.label", true},
                                {1, "legends.dreamcast.gateway.label", true}};
    fixture.approach();
    fixture.choose(6);
    REQUIRE(fixture.scene.dialogue().hintMenu().reading());
    const auto place = fixture.scene.dialogue().hintMenu().page().itemArea(row);
    PlayScene::Inputs click{};
    click[1].menu.pointer = Vec2{place.x + place.width * .5f, place.y + place.height * .5f};
    click[1].menu.pointerPressed = true;
    fixture.step(click);
    const GatewayDestination chosen = row == 0 ? GatewayDestination{} : GatewayDestination{1};
    REQUIRE(fixture.scene.dialogue().gateway().destination() == chosen);
    CHECK_FALSE(fixture.scene.dialogue().hintMenu().active());
    // Held where they chose, nobody pausing, both are teleported away as the good wizard takes
    // a party; the Tower's own way out through its portals never begins.
    const std::array stood{fixture.scene.actor(0)->position(), fixture.scene.actor(1)->position()};
    const auto teleports = [&] {
        usize count = 0;
        for (usize i = 0; i < fixture.scene.combat().effects().count(); ++i) {
            count +=
                fixture.scene.combat().effects().effect(i).name == PartyTeleport::kEffect ? 1 : 0;
        }
        return count;
    };
    const usize before = teleports();
    PlayScene::Inputs walk{};
    walk[0].move = {{0.0f, 1.0f}, 1.0f};
    walk[1].move = {{0.0f, 1.0f}, 1.0f};
    PlayOutcome outcome = PlayOutcome::Running;
    usize sparkled = 0;
    for (u32 update = 0; update < 600 && outcome == PlayOutcome::Running; ++update) {
        CHECK_FALSE(fixture.scene.canPause(0));
        CHECK_FALSE(fixture.scene.canPause(1));
        outcome = fixture.scene.update(seconds, walk);
        sparkled = std::max(sparkled, teleports() - before);
        for (s32 seat = 0; seat < 2; ++seat) {
            CHECK(glm::distance(fixture.scene.actor(seat)->position(),
                                stood[static_cast<usize>(seat)]) < 1e-4f);
        }
        CHECK_FALSE(fixture.level->travelRequested());
        CHECK_FALSE(fixture.level->departure());
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    CHECK(sparkled == 2); // one at each member's feet
    CHECK(fixture.scene.gatewayDeparture() == chosen);
    CHECK(fixture.scene.travel().transition().covering());
    // A place that does not open leaves the party where it stood, free to pause and walk on.
    REQUIRE(fixture.scene.cancelGatewayDeparture());
    CHECK_FALSE(fixture.scene.leaving());
    CHECK(fixture.scene.canPause(1));
    fixture.step(walk, seconds);
    CHECK_FALSE(fixture.scene.gatewayDeparture());
}

TEST_CASE("Native Tower return presents new milestones once and restores the matching History",
          "[legends][sumner-integration][native-progress-flow][assets]") {
    SumnerScene fixture;
    const auto before = fixture.scene.party();
    const auto* save = fixture.scene.liveSave(1);
    REQUIRE(save);
    auto updated = *save;
    auto& native = updated.progress().legendsProgress(LegendsPlatform::N64);
    native.obelisks = 7;
    native.runestones = 1;
    native.shards = 1;
    REQUIRE(native.recordCompleted("mount6"));
    // Pass through the real save serialization boundary before the Tower sees
    // these pieces. Neither the GDL nor Dreamcast campaign authorizes this gate.
    REQUIRE(fixture.scene.replaceSave(1, CharacterSave::fromJson(updated.toJson())));
    const auto returned = fixture.scene.party();
    REQUIRE(fixture.level->announceProgress(before, returned));
    fixture.step();
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    REQUIRE(ceremony->active());
    CHECK_FALSE(fixture.scene.scroll().active());
    CHECK_FALSE(fixture.level->opponentsReady());
    CHECK(ceremony->displayedProgress().runestones == 0);
    CHECK(ceremony->displayedProgress().shards == 0);
    std::vector<std::string> gestures;
    std::vector<u32> captions;
    bool captionDrawn = false;
    const Vec3 stationary = fixture.scene.actor(1)->position();
    for (u32 i = 0; i < 6000 && ceremony->active(); ++i) {
        const std::string gesture{ceremony->gesture()};
        if (std::ranges::find(gestures, gesture) == gestures.end()) {
            gestures.push_back(gesture);
        }
        if (const auto text = ceremony->caption();
            text && std::ranges::find(captions, *text) == captions.end()) {
            captions.push_back(*text);
        }
        if (!captionDrawn && ceremony->caption() == 541U && ceremony->captionOpacity() >= 1) {
            captionDrawn = true;
            const auto* style = fixture.level->messagePresentation();
            REQUIRE(style);
            Canvas canvas;
            fixture.device.draws.clear();
            canvas.begin(fixture.device, Mat4{1});
            fixture.level->drawEntranceTitle(canvas, 512);
            canvas.end();
            REQUIRE(fixture.device.draws.size() == 1);
            const auto drawn = fixture.device.draws.front();
            fixture.device.draws.clear();
            canvas.begin(fixture.device, Mat4{1});
            {
                const CanvasFrame frame{canvas, LegendsN64Frame::transform()};
                const std::string_view line =
                    fixture.strings.get(legendsN64CeremonyCaptionKey(541));
                const usize feed = line.find('\n');
                REQUIRE(feed != std::string_view::npos);
                for (const auto& [part, top] :
                     {std::pair{line.substr(0, feed), 30}, std::pair{line.substr(feed + 1), 41}}) {
                    style->text().draw(
                        canvas, 42, top, part,
                        {.scale = style->scale(), .color = Color::black(), .expand = 1});
                    style->text().draw(canvas, 42, top, part,
                                       {.scale = style->scale(), .color = Color::white()});
                }
            }
            canvas.end();
            REQUIRE(fixture.device.draws.size() == 1);
            CHECK(fixture.device.draws.front().vertices == drawn.vertices);
            CHECK(fixture.device.draws.front().transform == drawn.transform);
            fixture.device.draws.clear();
        }
        PlayScene::Inputs attemptedMovement{};
        attemptedMovement[1].move = {{1, 0}, 1};
        attemptedMovement[1].attackPressed = true;
        fixture.step(attemptedMovement);
        if (ceremony->active()) {
            CHECK(fixture.scene.actor(1)->position() == stationary);
        }
    }
    CHECK_FALSE(ceremony->active());
    CHECK(fixture.level->opponentsReady());
    CHECK(ceremony->displayedProgress().runestones == 1);
    CHECK(ceremony->displayedProgress().shards == 1);
    CHECK(ceremony->displayedProgress().obelisks == 7);
    CHECK(captions == std::vector<u32>{541, 523, 524, 531, 532});
    CHECK(captionDrawn);
    for (const auto* const gesture : {"MKRU", "STRT", "ODOR", "SHD1", "SHDR"}) {
        CHECK(std::ranges::find(gestures, gesture) != gestures.end());
    }
    CHECK_FALSE(fixture.scene.scroll().active());
    CHECK_FALSE(fixture.level->announceProgress(returned, returned));
    fixture.step();
    CHECK_FALSE(fixture.scene.scroll().active());
    CHECK_FALSE(ceremony->pending());
    fixture.approach();
    fixture.choose(5);
    CHECK(fixture.readPages() == words(fixture.strings.get(legendsN64SumnerHistoryKey(12))));
}

TEST_CASE("The N64 Tower plays its ending for a party come from Skorne's fall, then gives "
          "Sumner's last page",
          "[legends][sumner-integration][tower-ceremony][ending][assets]") {
    SumnerScene fixture{std::nullopt, false, false, true};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    REQUIRE(ceremony->pending());
    CHECK(fixture.level->adapter().towerGarm() == nullptr);
    // The ceremony holds play through its thirty-seven seconds and the return after them.
    bool garmShown = false;
    bool garmFaded = false;
    bool flamesShown = false;
    f32 tallestFlames = 0;
    std::vector<u32> captions;
    constexpr u32 kLongest = 60 * 30;
    for (u32 update = 0; update < kLongest && (ceremony->pending() || ceremony->active());
         ++update) {
        fixture.step({}, 1.0 / 30);
        if (fixture.level->adapter().towerGarm() != nullptr) {
            garmShown = true;
        }
        if (const auto banishment = ceremony->banishment()) {
            garmFaded = garmFaded || (garmShown && !banishment->garmShown);
            // His flames burn low about the circle from the first and rise to swallow him: only
            // their height is the script's, their width the circle's own.
            if (banishment->flameHeight > 0) {
                const ItemFigure* const fire = fixture.level->adapter().towerEndingFire();
                REQUIRE(fire != nullptr);
                CHECK(fire->transform()[0][0] == Catch::Approx(1.0f));
                CHECK(fire->transform()[1][1] == Catch::Approx(banishment->flameHeight));
                CHECK(fire->transform()[2][2] == Catch::Approx(1.0f));
                flamesShown = true;
                tallestFlames = std::max(tallestFlames, banishment->flameHeight);
            }
        }
        // The cutscene has the screen to itself until it hands play back.
        if (ceremony->active()) {
            CHECK(fixture.level->cutscenePlaying());
        }
        if (const auto caption = ceremony->caption();
            caption && (captions.empty() || captions.back() != *caption)) {
            captions.push_back(*caption);
        }
        if (ceremony->active()) {
            CHECK_FALSE(fixture.level->opponentsReady());
        }
    }
    REQUIRE_FALSE(ceremony->active());
    CHECK(garmShown);
    CHECK(garmFaded);
    CHECK(flamesShown);
    CHECK(tallestFlames > 1);
    CHECK(fixture.level->adapter().towerGarm() == nullptr);
    CHECK(fixture.level->adapter().towerEndingFire() == nullptr);
    // Sumner's four lines over it, each in the game's own text.
    CHECK(captions == std::vector<u32>{556, 557, 558, 559});
    for (const u32 caption : captions) {
        CAPTURE(caption);
        CHECK(fixture.strings.has(legendsN64CeremonyCaptionKey(caption)));
    }
    // Back in play, the page that closes his history opens unasked: the one that names the
    // halo the victory gave.
    for (u32 update = 0; update < 120 && !fixture.scene.scroll().active(); ++update) {
        fixture.step({}, 1.0 / 30);
    }
    REQUIRE(fixture.scene.scroll().active());
    CHECK_FALSE(fixture.level->cutscenePlaying());
    std::string page;
    for (const auto& line : fixture.scene.scroll().lines()) {
        page += line + ' ';
    }
    CHECK(words(page).find("Halo of Light") != std::string::npos);
}

TEST_CASE("A Tower return opens on its ceremony with the party standing, turned to face Sumner",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    SumnerScene fixture{brought};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    REQUIRE(ceremony->pending());
    REQUIRE_FALSE(ceremony->active());
    // Setup e08694e4 opens the visit in state 0x12, whose arrival (game.bin e004b070) stands
    // the party without e004b098's entrance effect. The arrival hold itself still runs.
    CHECK(fixture.scene.spawning());
    CHECK(fixture.scene.travel().arrival().effectCount() == 0);
    // e0860198 stands Sumner at e086a678; the cut (e0860620) turns each arrived player to
    // e0010e50's arc tangent of his x and z offsets, through e0048acc. Sumner keeps his yaw.
    const auto overlay = readFile(fixture.root / "_program/Tower.bin");
    const auto coordinate = [&](usize at) { return std::bit_cast<f32>(readU32BE(overlay, at)); };
    const Vec3 sumner{coordinate(0xa678), coordinate(0xa67c), coordinate(0xa680)};
    /// Radians a member's facing must lie from the start's heading for the turn to show.
    constexpr f32 kTurned = .5f;
    const auto checkFacing = [&] {
        for (s32 seat = 0; seat < 2; ++seat) {
            const auto* actor = fixture.scene.actor(seat);
            REQUIRE(actor);
            const Vec3 offset = sumner - actor->position();
            const f32 facing = portable::atan2(offset.x, offset.z);
            CAPTURE(seat, fixture.arrivalYaw);
            CHECK(actor->yaw() == facing);
            CHECK(std::abs(std::remainder(facing - fixture.arrivalYaw, kTwoPi)) > kTurned);
        }
    };
    checkFacing();
    // The first update cuts to his shot, the party held still as it was turned.
    fixture.step();
    REQUIRE(ceremony->active());
    checkFacing();
}

TEST_CASE("An N64 Tower ceremony's first Select comes a whole 30 Hz update after its cut",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    SumnerScene fixture{brought};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    // State 0x12's handler (game.bin e0045208) runs one dispatcher case an update. Case 0
    // cuts and starts REDY, held at its first frame through that update's gesture pass;
    // case 1, the first Select, comes on the next 30 Hz update, and its pass moves REDY on.
    const auto cut = [&](f64 seconds) {
        fixture.step({}, seconds);
        REQUIRE(ceremony->active());
        CHECK(ceremony->gesture() == "REDY");
        CHECK(ceremony->gestureFrame() == 0);
    };
    SECTION("at 60 updates a second") {
        cut(1.0 / 60);
        fixture.step({}, 1.0 / 60);
        CHECK(ceremony->gestureFrame() == 0);
        fixture.step({}, 1.0 / 60);
        CHECK(ceremony->gestureFrame() > 0);
    }
    SECTION("at 30 updates a second") {
        cut(1.0 / 30);
        fixture.step({}, 1.0 / 30);
        CHECK(ceremony->gestureFrame() > 0);
    }
}

namespace {
/** Sumner where e0860198 stands him, e086a678 in Tower.bin. */
Vec3 towerSumner(const std::filesystem::path& root) {
    const auto overlay = readFile(root / "_program/Tower.bin");
    const auto coordinate = [&](usize at) { return std::bit_cast<f32>(readU32BE(overlay, at)); };
    return {coordinate(0xa678), coordinate(0xa67c), coordinate(0xa680)};
}

/** e0860620's cut eye: 30 back from the midpoint of the party's mean feet and Sumner along
 * e007d53c's pitch 0x3f060a92 and yaw 0x3f860a92. */
Vec3 sumnerCutEye(const Vec3& feet, const Vec3& sumner) {
    WorldCamera orbit;
    orbit.pitch = std::bit_cast<f32>(0x3f060a92U);
    orbit.yaw = std::bit_cast<f32>(0x3f860a92U);
    return (feet + sumner) * .5f - orbit.forward() * 30.0f;
}
} // namespace

TEST_CASE("An N64 Tower return's cut shows on its Select, about the party and Sumner",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    SumnerScene fixture{brought};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    const auto gameplay = fixture.level->camera();
    REQUIRE(gameplay);
    // The shots turn about the feet the camera follows, the party it opened on (e086007c).
    const Vec3 feet =
        (fixture.scene.actor(0)->position() + fixture.scene.actor(1)->position()) * .5f;
    const Vec3 sumner = towerSumner(fixture.root);
    // Case 0 installs no view; the stone's Select a whole update later (e086239c(1, 0)) builds
    // the cut.
    fixture.step({}, 1.0 / 30);
    REQUIRE(ceremony->active());
    CHECK(fixture.level->camera() == gameplay);
    fixture.step({}, 1.0 / 30);
    const auto cut = fixture.level->camera();
    REQUIRE(cut);
    CHECK(glm::distance(cut->position, sumnerCutEye(feet, sumner)) < 1e-4f);
    CHECK(glm::distance(cut->forward(), glm::normalize(sumner + Vec3{0, 3, 0} - cut->position)) <
          1e-5f);
}

TEST_CASE("An N64 Tower return's cut turns about the members standing and not one who fell",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    SumnerScene fixture{brought, true};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    REQUIRE(ceremony->pending());
    // The scene keeps the fallen member waiting where it came in, untouched by the opening's
    // turn; e086007c's mean, like that turn, takes only the arrived players.
    const auto* fallen = fixture.scene.actor(0);
    const auto* standing = fixture.scene.actor(1);
    REQUIRE(fallen);
    REQUIRE(standing);
    REQUIRE(glm::distance(fallen->position(), standing->position()) > 1);
    CHECK(fallen->yaw() == fixture.arrivalYaw);
    fixture.step({}, 1.0 / 30);
    fixture.step({}, 1.0 / 30);
    const auto cut = fixture.level->camera();
    REQUIRE(cut);
    const Vec3 sumner = towerSumner(fixture.root);
    CHECK(glm::distance(cut->position, sumnerCutEye(standing->position(), sumner)) < 1e-4f);
    // Through the whole hold, past the rune's shot and the hand-back, only the standing member
    // turns: the scene hands the level no member who fell.
    REQUIRE(ceremony->active());
    bool shot = false;
    for (s32 update = 0; update < 600 && ceremony->active(); ++update) {
        CAPTURE(update);
        fixture.step({}, 1.0 / 30);
        shot |= ceremony->partyFacingTarget().value_or(sumner) != sumner;
        CHECK(fallen->yaw() == fixture.arrivalYaw);
    }
    REQUIRE_FALSE(ceremony->active());
    CHECK(shot);
    CHECK(standing->yaw() == fixture.arrivalYaw);
}

TEST_CASE("An N64 Tower return turns its held party to each shot's focus and back to its arrival",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    SumnerScene fixture{brought};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    // On every update of the hold, its arrival and the script after it, the scene hands the
    // standing pair over and Tower.bin's e0860d1c draws each facing the party's target: Sumner
    // from the cut, then the stone circle over e086967c from the rune's shot, which falls
    // inside the arrival.
    const auto facing = [&](s32 seat, const Vec3& target) {
        const auto* actor = fixture.scene.actor(seat);
        REQUIRE(actor);
        return portable::atan2(target.x - actor->position().x, target.z - actor->position().z);
    };
    std::vector<Vec3> targets;
    bool shotInArrival = false;
    for (s32 update = 0; update < 600 && (update == 0 || ceremony->active()); ++update) {
        CAPTURE(update);
        fixture.step({}, 1.0 / 30);
        const auto target = ceremony->partyFacingTarget();
        if (!target) {
            continue;
        }
        if (targets.empty() || targets.back() != *target) {
            targets.push_back(*target);
            shotInArrival |= targets.size() == 2 && fixture.scene.spawning();
        }
        for (s32 seat = 0; seat < 2; ++seat) {
            CAPTURE(seat);
            CHECK(fixture.scene.actor(seat)->yaw() == facing(seat, *target));
        }
    }
    REQUIRE_FALSE(ceremony->active());
    const Vec3 sumner = towerSumner(fixture.root);
    const auto overlay = readFile(fixture.root / "_program/Tower.bin");
    const auto coordinate = [&](usize at) { return std::bit_cast<f32>(readU32BE(overlay, at)); };
    const Vec3 circle{coordinate(0x967c), coordinate(0x9680) + 5, coordinate(0x9684)};
    CHECK(targets == std::vector<Vec3>{sumner, circle});
    CHECK(shotInArrival);
    // The hand-back's update turns the pair back to the heading it came in at, as game.bin's
    // e0048b2c turns each standing player to its record's +0xa8, and play keeps it there while
    // the pair stands.
    for (s32 seat = 0; seat < 2; ++seat) {
        CAPTURE(seat);
        CHECK(fixture.scene.actor(seat)->yaw() == fixture.arrivalYaw);
    }
    for (s32 update = 0; update < 30; ++update) {
        fixture.step({}, 1.0 / 30);
        for (s32 seat = 0; seat < 2; ++seat) {
            CAPTURE(update, seat);
            CHECK(fixture.scene.actor(seat)->yaw() == fixture.arrivalYaw);
        }
    }
}

TEST_CASE("An N64 Tower ceremony the podium's party update opens turns about that party",
          "[legends][sumner-integration][tower-ceremony][assets]") {
    LegendsProgress brought;
    brought.runestones = 1;
    const SumnerScene fixture{brought};
    const auto* ceremony = fixture.level->adapter().towerCeremony();
    REQUIRE(ceremony);
    REQUIRE(ceremony->pending());
    // The party update opens a pending ceremony from the standing members it is handed, away
    // from those the camera follows; their mean is (-4, 0, -16).
    CharacterSave save;
    save.progress().health = 500;
    PlayerActor first;
    PlayerActor second;
    first.spawn(0, save, nullptr, Vec3{-6, 0, -20}, 0);
    second.spawn(1, save, nullptr, Vec3{-2, 0, -12}, 0);
    std::array<PlayerActor*, 2> party{&first, &second};
    fixture.level->updateParty(party, 1.0f / 30, false);
    REQUIRE(ceremony->active());
    fixture.level->update(1.0f / 30, false);
    CHECK(glm::distance(ceremony->camera().position,
                        sumnerCutEye({-4, 0, -16}, towerSumner(fixture.root))) < 1e-4f);
}
