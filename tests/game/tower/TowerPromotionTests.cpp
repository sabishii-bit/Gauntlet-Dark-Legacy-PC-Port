#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "RecordedDrawChecks.h"
#include "TestSupport.h"
#include "game/tower/TowerPromotion.h"

namespace {
using namespace gdl;
using namespace gdl::game;

void texts(MessageTable& table) {
    const auto path = test::scratchDirectory("tower-promotion-texts") / "text.json";
    writeTextFile(path, R"({"messages":[
        {"name":"NEWLEVEL","lines":["%s %s is now\na level %d %s!\n"]},
        {"name":"PLAYER_COLOR_LC","lines":["Yellow","Blue","Red","Green"]},
        {"name":"PLAYER_CLASS_LC","lines":["Warrior"]},
        {"name":"WAR_RANK","lines":["Fighter","Hero","Veteran","Champion","Master"]},
        {"name":"LEGEND","lines":["Legend"]}]})");
    REQUIRE(table.load(path));
}

void spawn(PlayerRuntime& player, s32 id, s32 level, s32 awarded) {
    CharacterSave save;
    save.progress().experience = levelExperience(level);
    save.progress().promotedLevel = awarded;
    player.actor.spawn(id, save, nullptr, Vec3{0}, 0);
}

TEST_CASE("tower promotions wait for their lead-in, award beats and completed speech",
          "[game][screens][promotion]") {
    std::array<PlayerRuntime, 2> party;
    spawn(party[0], 3, 30, 29);
    spawn(party[1], 1, 80, 79);
    TowerPromotion promotion;
    MessageTable strings;
    texts(strings);
    promotion.begin(party, strings);
    REQUIRE(promotion.active());
    REQUIRE(promotion.current()->partyIndex == 0);
    REQUIRE(promotion.current()->voice == "S_EXP30WAR");
    REQUIRE(promotion.current()->caption == "Yellow Warrior is now\na level 30 Hero!\n");
    REQUIRE_FALSE(promotion.update(119, false).voice);
    REQUIRE(promotion.shown() == 0);
    REQUIRE(promotion.update(1, false).voice);
    REQUIRE_FALSE(promotion.update(239, true).award);
    REQUIRE(promotion.update(1, true).award);
    REQUIRE_FALSE(promotion.update(29, true).gem);
    REQUIRE(promotion.update(1, true).gem);
    promotion.update(1000, true);
    REQUIRE(promotion.current()->partyIndex == 0); // voice still playing
    promotion.update(1, false);
    REQUIRE(promotion.current()->partyIndex == 1);
    REQUIRE(promotion.current()->voice == "S_EXP80WAR");
    REQUIRE(promotion.update(0, false).voice); // no second lead-in
    const auto cues = promotion.update(360, false);
    REQUIRE(cues.award);
    REQUIRE(cues.gem);
    REQUIRE(promotion.active()); // consumers must receive the awards before advancing
    promotion.update(1, false);
    REQUIRE_FALSE(promotion.active());
    REQUIRE(promotion.current() == nullptr);
    REQUIRE_FALSE(promotion.update(60, false).voice);
}

TEST_CASE("ordinary levels and awarded or fallen characters do not queue promotions",
          "[game][screens][promotion]") {
    std::array<PlayerRuntime, 4> party;
    spawn(party[0], 0, 19, 10);
    spawn(party[1], 1, 30, 30);
    spawn(party[2], 2, 80, 79);
    party[2].life = PlayerLife::InTower;
    spawn(party[3], 3, 99, 90);
    TowerPromotion promotion;
    MessageTable strings;
    texts(strings);
    promotion.begin(party, strings);
    REQUIRE(promotion.current()->partyIndex == 3);
    REQUIRE(promotion.current()->voice == "S_EXP99ALL");
    REQUIRE(promotion.current()->caption == "Yellow Warrior is now\na level 99 Legend!\n");
    party[3].actor.save().progress().promotedLevel = 99;
    promotion.begin(party, strings);
    REQUIRE_FALSE(promotion.active());
}

TEST_CASE("a catch-up promotion announces the attained level once, not each missed decade",
          "[game][screens][promotion]") {
    std::array<PlayerRuntime, 1> party;
    spawn(party[0], 0, 47, 9);
    TowerPromotion promotion;
    MessageTable strings;
    texts(strings);
    promotion.begin(party, strings);
    REQUIRE(promotion.current()->level == 47);
    REQUIRE(promotion.current()->voice == "S_EXP40WAR");
    REQUIRE(promotion.current()->caption == "Yellow Warrior is now\na level 47 Veteran!\n");
    promotion.update(1000, false);
    promotion.update(1, false);
    REQUIRE_FALSE(promotion.active());
}
TEST_CASE("promotion captions stay in the bottom bar while typing", "[game][promotion]") {
    MessageTable strings;
    texts(strings);
    std::array<PlayerRuntime, 1> party;
    spawn(party[0], 0, 30, 29);
    TowerPromotion promotion;
    promotion.begin(party, strings);
    std::vector<BitmapGlyph> glyphs;
    for (s32 c = 33; c < 127; ++c) {
        glyphs.push_back({c, 8, 0, 0});
    }
    const auto font = BitmapFont::fromGlyphs(32, 4, std::move(glyphs));
    test::FakeTexture sheet{128, 128};
    TextPainter text;
    text.setFont(&font, &sheet);
    test::FakeRenderDevice device;
    Canvas canvas;
    promotion.update(122, false);
    canvas.begin(device, Mat4{1});
    promotion.drawCaption(canvas, text, 512, 384);
    canvas.end();
    REQUIRE_FALSE(device.draws.empty());
    const auto first = test::minCorner(device.draws.front());
    REQUIRE(first.y >= 312);
    promotion.update(100, true);
    device.draws.clear();
    canvas.begin(device, Mat4{1});
    promotion.drawCaption(canvas, text, 512, 384);
    canvas.end();
    REQUIRE(test::minCorner(device.draws.front()) == first);
}

TEST_CASE("tower wizard exports include and render his animated body",
          "[game][promotion][assets]") {
    const auto root =
        test::assetOrSkip("ITEMS/LEVELL/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(root / "ITEMS/LEVELL"));
    const auto wizard = items.trees.find("WIZARD");
    REQUIRE(wizard.has_value());
    const auto& tree = items.trees.tree(*wizard);
    const auto body = tree.findNode("OANIM");
    REQUIRE(body.has_value());
    INFO("Refresh tower exports with gdlunpack <asset-root> <unpacked-root> --only LEVELL");
    REQUIRE_FALSE(tree.nodes[*body].objectFrames.empty());
    WorldLayout layout;
    REQUIRE(layout.load(root / "LEVELS/LEVELL1"));
    std::array<PlayerRuntime, 1> party;
    spawn(party[0], 0, 30, 29);
    MessageTable strings;
    texts(strings);
    TowerPromotion promotion;
    promotion.begin(party, strings);
    promotion.bind(device, items, layout, party);
    REQUIRE(promotion.camera().has_value());
    const Vec3 wizardPosition{promotion.wizardTransform()[3]};
    const Vec3 wizardFacing{promotion.wizardTransform()[2]};
    // The visible front faces the ceremony camera rather than showing its back.
    REQUIRE(glm::dot(wizardFacing, promotion.camera()->position - wizardPosition) > 0);
    promotion.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() >= 25);
    for (const auto& draw : device.draws) {
        REQUIRE(draw.blend() == BlendMode::Additive);
        REQUIRE_FALSE(draw.state.depthWrite);
    }
}

TEST_CASE("a promotion stands the wizard where a tower without marks says, seen from its view",
          "[game][promotion][assets]") {
    const auto root =
        test::assetOrSkip("ITEMS/LEVELL/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(root / "ITEMS/LEVELL"));
    std::array<PlayerRuntime, 1> party;
    spawn(party[0], 0, 30, 29);
    MessageTable strings;
    texts(strings);
    WorldCamera view;
    view.position = {4, 20, -30};
    view.pitch = 0.3f;
    view.yaw = 0.5f;
    // With nobody owed a promotion nothing is stood.
    TowerPromotion idle;
    idle.stand(device, items, {1, 2, 3}, 0, view);
    CHECK_FALSE(idle.camera());
    CHECK(idle.tree() == nullptr);

    TowerPromotion promotion;
    promotion.begin(party, strings);
    REQUIRE(promotion.active());
    promotion.stand(device, items, {10, 2, 30}, kPi / 2, view);
    REQUIRE(promotion.camera());
    CHECK(*promotion.camera() == view);
    CHECK(Vec3{promotion.wizardTransform()[3]} == Vec3{10, 2, 30});
    // Turned a quarter about, his front looks along +x.
    const Vec3 facing{promotion.wizardTransform()[2]};
    CHECK(facing.x > 0.99f);
    REQUIRE(promotion.tree() != nullptr);
    promotion.draw(device, Mat4{1}, {});
    CHECK(device.draws.size() >= 25);
}

TEST_CASE("the tower wizard's posed head and hands ride above his robe",
          "[game][promotion][assets]") {
    const auto root =
        test::assetOrSkip("ITEMS/LEVELL/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(root / "ITEMS/LEVELL"));
    WorldLayout layout;
    REQUIRE(layout.load(root / "LEVELS/LEVELL1"));
    std::array<PlayerRuntime, 1> party;
    spawn(party[0], 0, 30, 29);
    MessageTable strings;
    texts(strings);
    TowerPromotion promotion;
    promotion.begin(party, strings);
    promotion.bind(device, items, layout, party);
    const auto wizard = items.trees.find("WIZARD");
    REQUIRE(wizard.has_value());
    const auto& tree = items.trees.tree(*wizard);
    // A piece's textures, by the node that wears it.
    const auto texturesOf = [&](std::string_view node) {
        const auto index = tree.findNode(node);
        REQUIRE(index.has_value());
        const auto model = items.models.find(tree.nodes[*index].object);
        REQUIRE(model.has_value());
        std::vector<const Texture*> textures;
        for (const auto& part : items.models.mesh(*model).parts) {
            textures.push_back(&items.textures.texture(device, part.texture));
        }
        return textures;
    };
    const auto head = texturesOf("BODY1_NEC");
    const auto abdomen = texturesOf("BODY1_ABD");
    const auto hand = texturesOf("BODY1_L_W");
    const Vec3 feet{promotion.wizardTransform()[3]};
    // The lowest point drawn with a piece's textures, over the wizard's feet.
    const auto lowest = [&](const std::vector<const Texture*>& textures) {
        f32 low = std::numeric_limits<f32>::max();
        for (const auto& draw : device.draws) {
            if (std::ranges::find(textures, draw.texture) == textures.end()) {
                continue;
            }
            for (const auto& v : draw.vertices) {
                low = std::min(low, v.position.y - feet.y);
            }
        }
        REQUIRE(low < std::numeric_limits<f32>::max());
        return low;
    };
    // BODY1 hangs the rigid pieces ten units up the tree; the robe reaches the floor.
    constexpr f32 kBodyHeight = 10.0f;
    constexpr f32 kHem = 5.0f;
    for (s32 step = 0; step < 4; ++step) {
        device.draws.clear();
        promotion.draw(device, Mat4{1}, {});
        f32 hem = std::numeric_limits<f32>::max();
        for (const auto& draw : device.draws) {
            hem = std::min(hem, test::minCorner(draw).y - feet.y);
        }
        REQUIRE(hem < kHem);
        REQUIRE(lowest(abdomen) > kBodyHeight);
        REQUIRE(lowest(head) > lowest(abdomen));
        REQUIRE(lowest(hand) > kBodyHeight);
        promotion.animate(0.5f);
    }
}
TEST_CASE("native tower promotion rewind preserves awards captions and wizard motion",
          "[local-rewind][promotion-local-rewind][assets]") {
    const auto root =
        test::assetOrSkip("ITEMS/LEVELL/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(root / "ITEMS/LEVELL"));
    WorldLayout layout;
    REQUIRE(layout.load(root / "LEVELS/LEVELL1"));
    std::array<PlayerRuntime, 2> party;
    spawn(party[0], 0, 30, 29);
    spawn(party[1], 1, 80, 79);
    MessageTable strings;
    texts(strings);
    TowerPromotion actual;
    TowerPromotion expected;
    TowerPromotion foreign;
    for (auto* promotion : {&actual, &expected}) {
        promotion->begin(party, strings);
        promotion->bind(device, items, layout, party);
    }
    const auto textures = device.texturesCreated;
    TowerPromotion::LocalSnapshot saved;
    CHECK_FALSE(actual.restoreLocal(saved));
    for (s32 window = 0; window < 192; ++window) {
        CAPTURE(window);
        const s32 distance = window % 8 + 1;
        actual.saveLocal(saved);
        CHECK_FALSE(foreign.restoreLocal(saved));
        device.draws.clear();
        actual.draw(device, Mat4{1}, {}, 0.37f);
        const auto before = device.draws;
        for (s32 tick = 0; tick < distance; ++tick) {
            actual.capturePresentation();
            actual.update(71, true);
            actual.animate(0.13f);
        }
        REQUIRE(actual.restoreLocal(saved));
        device.draws.clear();
        actual.draw(device, Mat4{1}, {}, 0.37f);
        REQUIRE(device.draws.size() == before.size());
        for (usize i = 0; i < before.size(); ++i) {
            test::checkRecordedDraw(device.draws[i], before[i]);
        }
        for (s32 tick = 0; tick < distance; ++tick) {
            actual.capturePresentation();
            expected.capturePresentation();
            const auto a = actual.update(2, false);
            const auto b = expected.update(2, false);
            CHECK(a.voice == b.voice);
            CHECK(a.award == b.award);
            CHECK(a.gem == b.gem);
            actual.animate(1.0f / 30);
            expected.animate(1.0f / 30);
            CHECK(actual.shown() == expected.shown());
            CHECK(actual.active() == expected.active());
            if (actual.active()) {
                CHECK(actual.current()->partyIndex == expected.current()->partyIndex);
                CHECK(actual.current()->caption == expected.current()->caption);
            }
            CHECK(actual.animation().frame() == expected.animation().frame());
            CHECK(actual.textureFrame() == expected.textureFrame());
        }
        device.draws.clear();
        expected.draw(device, Mat4{1}, {}, 0.37f);
        const auto reference = device.draws;
        device.draws.clear();
        actual.draw(device, Mat4{1}, {}, 0.37f);
        REQUIRE(device.draws.size() == reference.size());
        for (usize i = 0; i < reference.size(); ++i) {
            test::checkRecordedDraw(device.draws[i], reference[i]);
        }
    }
    CHECK_FALSE(actual.active());
    CHECK(device.texturesCreated == textures);
    CHECK(device.textureUpdates == 0);
    actual.clear();
    CHECK_FALSE(actual.restoreLocal(saved));
    actual.begin(party, strings);
    actual.saveLocal(saved);
    actual.bind(device, items, layout, party);
    CHECK_FALSE(actual.restoreLocal(saved));
}
} // namespace
