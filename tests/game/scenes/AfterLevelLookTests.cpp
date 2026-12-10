#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "TestSupport.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Fixture {
    test::FakeRenderDevice device;
    StringTable strings;
    GameConfig config;
    GameServices context;
    test::FakeShopStyles styles{device.idleWaits};
    std::array<PartyMember, 2> party;
    std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    std::filesystem::path root;

    Fixture() {
        root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.unpackedRoot = root;
        context.strings = &strings;
        context.config = &config;
        context.shopStyles = &styles;
        styles.offered = {{.id = "gone", .label = "shop.style.gone", .usable = false},
                          {.id = "fake", .label = "shop.style.fake", .usable = true}};
        CharacterSave first;
        first.name = "LOOKA";
        first.gold = 5000;
        CharacterSave third;
        third.name = "LOOKB";
        third.character = 1;
        party = {{{0, first}, {2, third}}};
    }

    bool open(AfterLevelScene& scene) {
        return scene.open(device, context, party, results, {1000, 100, 1000}, "G1");
    }
    void render(AfterLevelScene& scene) {
        device.draws.clear();
        scene.render(device, Mat4{1}, 512, 384);
    }
    /** Whether the frame last drawn shows Dark Legacy's own lane border. */
    bool drewDarkLegacy() {
        TextureSet art;
        REQUIRE(art.load(root / "SELECT"));
        const auto border = art.find("S1_BORDER");
        REQUIRE(border);
        const auto& pixels = art.image(*border).pixels;
        return std::ranges::any_of(device.draws, [&](const test::RecordedDraw& draw) {
            const auto* image = dynamic_cast<const test::FakeTexture*>(draw.texture);
            return image != nullptr && image->pixels == pixels;
        });
    }
    bool drewMarker() const {
        return std::ranges::any_of(device.draws, [](const test::RecordedDraw& draw) {
            return !draw.vertices.empty() &&
                   draw.vertices.front().color == test::FakeShopLook::kMarker;
        });
    }
};

TEST_CASE("the results and shop are Dark Legacy's own until another look is chosen and offered",
          "[shop][shop-look][assets]") {
    Fixture f;
    AfterLevelScene scene;
    // Dark Legacy's id asks the catalog for nothing.
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.asks == 0);
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    CHECK_FALSE(f.drewMarker());
    scene.close();

    // An id no expansion offers is kept in the settings and drawn as Dark Legacy's. The catalog,
    // which builds its list afresh at each ask, is asked once.
    f.config.display.shopStyle = "future";
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened.empty());
    CHECK(f.styles.asks == 1);
    scene.close();

    // So is one offered but not usable on this installation.
    f.config.display.shopStyle = "gone";
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened.empty());
    scene.close();

    // A look offered that does not open leaves Dark Legacy's; the opener has said why.
    f.config.display.shopStyle = "fake";
    f.styles.failing = true;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened == std::vector<std::string>{"fake"});
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    scene.close();

    // Final Stats and the campaign's last results are Dark Legacy's whatever is chosen.
    f.styles.failing = false;
    f.styles.opened.clear();
    for (const ShopVisit visit : {ShopVisit::FinalStats, ShopVisit::Completion}) {
        REQUIRE(
            scene.open(f.device, f.context, f.party, f.results, {1000, 100, 1000}, "H4", visit));
        CHECK(scene.lookId().empty());
        CHECK(f.styles.opened.empty());
        scene.close();
    }

    // Without a catalog the setting is never read into a look.
    f.context.shopStyles = nullptr;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
}

TEST_CASE("a chosen look draws the whole screen from the game's own session",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId() == "fake");
    CHECK(f.styles.partySize == 2);
    f.render(scene);
    CHECK(f.drewMarker());
    CHECK_FALSE(f.drewDarkLegacy());
    CHECK(f.styles.record.draws == 1);
    CHECK(f.styles.record.borrowed); // Dark Legacy's art is lent by name
    CHECK(f.styles.record.phasesSeen == std::vector<s32>{static_cast<s32>(ShopPhase::Tally)});

    // The session runs as it does under Dark Legacy's look: the same phases at the same steps.
    AfterLevelScene plain;
    GameServices plainContext = f.context;
    plainContext.shopStyles = nullptr;
    REQUIRE(plain.open(f.device, plainContext, f.party, f.results, {1000, 100, 1000}, "G1"));
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    for (const f64 seconds : {0.5, 9.5, 0.0, 1.0}) {
        const ShopSession::Inputs inputs = seconds == 0.0 ? select : ShopSession::Inputs{};
        CHECK(scene.update(seconds, inputs) == plain.update(seconds, inputs));
        for (usize lane = 0; lane < 2; ++lane) {
            CHECK(scene.session().lanes()[lane].phase == plain.session().lanes()[lane].phase);
            CHECK(scene.session().lanes()[lane].cursor == plain.session().lanes()[lane].cursor);
        }
    }
    f.render(scene);
    CHECK(f.styles.record.secondsSeen.back() == 11.0);
    CHECK(scene.session().lanes()[0].phase == ShopPhase::Shopping);

    // Closing waits for the device before the look's art goes.
    const u32 waits = f.device.idleWaits;
    scene.close();
    CHECK(f.styles.record.looksLetGo == 1);
    CHECK(f.styles.record.idleWaitsAtLetGo == waits + 1);
    plain.close();
}

TEST_CASE("a chosen look is handed the cues given since it last drew, once",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    REQUIRE_FALSE(scene.update(10, {}));
    ShopSession::Inputs select;
    select[0].select = true;
    scene.update(0, select);
    REQUIRE(scene.session().lanes()[0].phase == ShopPhase::Shopping);
    f.render(scene);
    ShopSession::Inputs down;
    down[0].down = true;
    scene.update(0, down);
    scene.update(1.0, {});
    scene.update(0, down);
    f.render(scene);
    f.render(scene);
    const auto& seen = f.styles.record.eventsSeen;
    REQUIRE(seen.size() == 3);
    // Both presses' cues, oldest first, in the frame after them, and in no other.
    CHECK(seen[1] == std::vector<ShopEvent>{{0, ShopCue::CursorNext}, {0, ShopCue::CursorNext}});
    CHECK(seen[2].empty());
}

TEST_CASE("the mouse presses what the chosen look lays out, in the look's own lanes",
          "[shop][shop-look][mouse][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    REQUIRE_FALSE(scene.update(10, {})); // the piles settle, Continue is offered
    f.render(scene);
    // The third seat's lane is the look's third column, x 200 to 300; its control stands at
    // the column's left top. A press there continues that lane and no other.
    ShopSession::Inputs inputs;
    inputs[2].pointer =
        Vec2{200 + test::FakeShopLook::kContinue.x + 5, test::FakeShopLook::kContinue.y + 5};
    inputs[2].pointerPressed = true;
    scene.update(0, inputs);
    CHECK(scene.session().lanes()[1].phase != ShopPhase::Tally);
    CHECK(scene.session().lanes()[0].phase == ShopPhase::Tally);
}

TEST_CASE("a look that throws is let go and Dark Legacy's draws that frame and after",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.throwsOnDraw = 2;
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    f.render(scene);
    CHECK(f.drewMarker());
    CHECK_FALSE(f.drewDarkLegacy());

    f.render(scene); // it throws: the frame is Dark Legacy's, whole
    CHECK(f.drewDarkLegacy());
    CHECK(scene.lookId().empty());
    CHECK(f.styles.record.looksLetGo == 0); // kept until the frame it threw in is drawn

    const u32 waits = f.device.idleWaits;
    scene.update(0.1, {});
    CHECK(f.styles.record.looksLetGo == 1);
    CHECK(f.styles.record.idleWaitsAtLetGo == waits + 1);
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    CHECK_FALSE(f.drewMarker());
    CHECK(f.styles.record.draws == 2);
    CHECK(f.styles.opened.size() == 1); // never asked for again on this screen
}

} // namespace
