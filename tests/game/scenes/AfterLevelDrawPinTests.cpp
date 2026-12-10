#include <array>
#include <format>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "DrawStreamDigest.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** What one seat presses on a step of the walk. */
enum class Press : u8 { None, Select, Down, Up, Back };

MenuInput pressed(Press press) {
    MenuInput input;
    input.select = press == Press::Select;
    input.down = press == Press::Down;
    input.up = press == Press::Up;
    input.back = press == Press::Back;
    return input;
}

/** One step of a walk through the screen: time passes, each of the two seats presses. */
struct Step {
    f64 seconds;
    Press first;
    Press third;
};

/** The frame drawn after each step, as "<phases> <digest>" lines: the two lanes' phases and
 * the SHA-256 of every draw of the frame. */
std::vector<std::string> walk(AfterLevelScene& scene, test::FakeRenderDevice& device,
                              std::span<const Step> steps) {
    std::vector<std::string> frames;
    const Mat4 projection{1};
    const auto frame = [&] {
        device.draws.clear();
        scene.render(device, projection, 512, 384);
        std::string phases;
        for (const ShopLane& lane : scene.session().lanes()) {
            phases += std::format("{}", static_cast<s32>(lane.phase));
        }
        frames.push_back(
            std::format("{} {}", phases, test::hexBytes(test::drawStreamDigest(device.draws))));
    };
    frame();
    for (const Step& step : steps) {
        ShopSession::Inputs inputs;
        inputs[0] = pressed(step.first);
        inputs[2] = pressed(step.third);
        scene.update(step.seconds, inputs);
        frame();
    }
    return frames;
}

struct Fixture {
    test::FakeRenderDevice device;
    StringTable strings;
    GameServices context;
    std::array<PartyMember, 2> party;

    Fixture() {
        const auto root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.unpackedRoot = root;
        context.strings = &strings;
        CharacterSave warrior;
        warrior.name = "PINA";
        warrior.gold = 5000;
        warrior.progress().health = 700;
        CharacterSave wizard;
        wizard.name = "PINB";
        wizard.character = 1;
        wizard.gold = 150;
        wizard.progress().health = 320;
        party = {{{0, warrior}, {2, wizard}}};
    }
};

void checkPinned(const std::vector<std::string>& frames, std::span<const std::string_view> pinned) {
    std::string listing;
    for (const std::string& frame : frames) {
        listing += std::format("        \"{}\",\n", frame);
    }
    INFO("frames drawn:\n" << listing);
    REQUIRE(frames.size() == pinned.size());
    for (usize i = 0; i < frames.size(); ++i) {
        CAPTURE(i);
        CHECK(frames[i] == pinned[i]);
    }
}

TEST_CASE("Dark Legacy's results and shop draw byte for byte what they did",
          "[shop][shop-draw-pin][assets]") {
    Fixture fixture;
    AfterLevelScene scene;
    const std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    REQUIRE(scene.open(fixture.device, fixture.context, fixture.party, results, {1000, 100, 1000},
                       "G1"));
    // The piles grow and settle; both go on to the shop; the first seat looks down its list,
    // buys, and leaves; the third leaves at once; both see their last pages out.
    constexpr std::array kSteps{
        Step{0.5, Press::None, Press::None},   Step{9.5, Press::None, Press::None},
        Step{0, Press::Select, Press::Select}, Step{0.25, Press::None, Press::None},
        Step{2, Press::None, Press::None},     Step{0, Press::Down, Press::None},
        Step{1, Press::None, Press::None},     Step{0, Press::Down, Press::Up},
        Step{1, Press::None, Press::None},     Step{0, Press::Select, Press::None},
        Step{0.2, Press::None, Press::None},   Step{1, Press::None, Press::None},
        Step{0, Press::Up, Press::Down},       Step{1, Press::None, Press::None},
        Step{0, Press::Up, Press::None},       Step{1, Press::None, Press::None},
        Step{0, Press::Select, Press::Select}, Step{0.5, Press::None, Press::None},
        Step{2, Press::None, Press::None},     Step{0, Press::Select, Press::Select},
        Step{0.5, Press::None, Press::None},   Step{2, Press::None, Press::None},
        Step{0, Press::Select, Press::Select}, Step{1, Press::None, Press::None},
    };
    constexpr std::array<std::string_view, 25> kPinned{
        "00 876c931e6d1609f3ad3b21eac55de8ae809495e82257ce0afb5d6fd739600d7c",
        "00 ee6926bbb2f16f25cc8baea26528bd8859f17a23171ede08312c181d8d844a29",
        "00 80905004dca2f0add4a86623e59d5cdeb180faf751ddc5375777ce85781fc358",
        "22 dfad6ea92cbe2a82092c7958dfbd6aafc345ea743b21d6635266ed8cb6313e4a",
        "22 b576e3b403cd1c0fab273492f5b9dff7c3e524f4fb952ed8def13363e8dfc123",
        "22 c57b4ebf0cf2e610b0095f288d8e54a3f1984a58e535a72827288e1edbf7ee8c",
        "22 1c6dcee5d9e697c961d1cb70a24d8e524bda426b75ab4f1a2c47f0cac6a59905",
        "22 1dadabb73add675a9ef8d6cb0a7898ebf7f625790017f446865ab3b4f629d56f",
        "22 7848d8681a785e866790f00c5c20e68e35fe08dc28310aa251e0630a70c64ff7",
        "22 587e38d8c9cc652b9af2dc24b6ea98b661125da794d8010017eefda1051ff99e",
        "22 a661f598d0f68b74677981697065eb6659541ee182d4c3573e7de7a04b075522",
        "22 8705061a26e4d2a0741eff9843f80dc8f11276fb37d71f1ee5cdcbd0680a5bf4",
        "22 7af7acd4417000c104fbc5749d307041c4e3490fdc3c90aa059dfc333cce3af5",
        "22 2960d1ed71849abc8564e74e8d4df89bf64593658cd9cd70687633305fb18b56",
        "22 10bf079d94a8bb059a621d3bc5a6946bc59b435cfd64d58a1bb96c21dc6b3193",
        "22 df4ced1ee47be2a45ba2da7d8bcb0f816a23a75059bc126a3259462d8a9bfeed",
        "22 2ae4a93799dd8006398c7f627b6a3015d44fafbb03a7737d64eee1d403f109bd",
        "33 de8bac872580da6229ffc2780ad27cacafd045bb314d3c58d050fca9a63c006c",
        "33 561ee2eba69bfb379951cc2884d58efff892a66e1cc86a042a0292795fe9a3b6",
        "33 d80b164055d56ad44a04814c149131d37443b5faa2b1eb2c25d9bea06af74985",
        "44 8d9f6cee0e79333cbffbd9dad872acb887e43de92f92f4483ad8b580a8f96792",
        "44 0cc98ccdc4e375c0dc02bff56be2ffcf6ddddde294f23e41c2b09d70e948d8ff",
        "44 eb0143517b3f00ef45d677adf2febc1e5b210a16c232646c90836c9360762f3c",
        "44 b9cb82f8db3553f0de4d47c0fb8f01ae46d2cce605f0daf39054d64b7069d4b5",
        "66 8072335b9d13d1574f4b99db54bb50e98ad0f3576bb160dbb758f562873bdef1",
    };
    checkPinned(walk(scene, fixture.device, kSteps), kPinned);
}

TEST_CASE("Dark Legacy's Final Stats draw byte for byte what they did",
          "[shop][shop-draw-pin][final-stats][assets]") {
    Fixture fixture;
    AfterLevelScene scene;
    const std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    REQUIRE(scene.open(fixture.device, fixture.context, fixture.party, results, {1000, 100, 1000},
                       "H4", ShopVisit::FinalStats));
    constexpr std::array kSteps{
        Step{0.5, Press::None, Press::None}, Step{2, Press::None, Press::None},
        Step{4, Press::None, Press::None},   Step{0, Press::Select, Press::Select},
        Step{1, Press::None, Press::None},
    };
    constexpr std::array<std::string_view, 6> kPinned{
        "55 ba1b080ddac1dfa8da42b8d1fcd7253a455057febe3a7c20496bd6ac34ba4c9f",
        "55 9957a664a02898982b6edd4d53c4edcacc1afee83cc60946bf1bc4fa4b6e53b6",
        "55 85c290d8c03fd46571c7a708415022b2198f95495b3e1bc9f939f5dba2b7d729",
        "55 6ad23713a4f6f56e3e988bd3ca9f7ad2b685435c4caf6d12270fcf3db8dbdf2a",
        "66 1392c453a7fdd117fdc00eeb6ae420020cd8b6aa00a182140bd30ab078877013",
        "66 4a6edd51272f5ae3ebbbd3ac22de48a08db120506aaf6a8f9905dbaf7a9c5144",
    };
    checkPinned(walk(scene, fixture.device, kSteps), kPinned);
}

} // namespace
