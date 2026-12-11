#include <array>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "DrawStreamDigest.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/scenes/TitleScene.h"
#include "game/widgets/BurnDialogueScroll.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** What is pressed on a step of the walk. */
enum class Press : u8 { None, Start, Select, Down, Back };

MenuInput pressed(Press press) {
    MenuInput input;
    input.start = press == Press::Start;
    input.select = press == Press::Select;
    input.down = press == Press::Down;
    input.back = press == Press::Back;
    return input;
}

/** One step of a walk through the title: ticks pass with a press; `again` draws the frame once
 * more without a step, as the title is drawn frozen under the netplay menus. */
struct Step {
    s32 ticks = 0;
    Press press = Press::None;
    bool again = false;
};

struct Fixture {
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    GameServices context;

    Fixture() {
        const auto root = test::assetOrSkip("TITLE/textures.ngc").parent_path().parent_path();
        test::assetOrSkip("STATIC/textures.ngc");
        test::assetOrSkip("POWERUPS/objects.ngc");
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        device.logCreatedTextures = true;
    }
};

/** The frame drawn: the title's clock, glow and screens, the device's texture counts so far,
 * and the SHA-256 of every draw of the frame. */
std::string drawn(TitleScene& scene, test::FakeRenderDevice& device) {
    device.draws.clear();
    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    const auto mark = [](bool on, char letter) { return on ? letter : '-'; };
    return std::format("{} {} {}{}{}{} {}/{} {}", scene.time(), scene.glowOpacity(),
                       mark(scene.menuOpen(), 'M'), mark(scene.optionsOpen(), 'O'),
                       mark(scene.burning(), 'B'), mark(scene.loading(), 'L'),
                       device.texturesCreated, device.textureUpdates,
                       test::hexBytes(test::drawStreamDigest(device.draws)));
}

/** The textures the title made as it opened, then the frame after each step of the walk. */
std::vector<std::string> walk(TitleScene& scene, test::FakeRenderDevice& device,
                              std::span<const Step> steps) {
    std::vector<std::string> frames;
    frames.push_back(test::hexBytes(test::createdTextureDigest(device.createdTextures)));
    frames.push_back(drawn(scene, device));
    for (const Step& step : steps) {
        scene.step(step.ticks, pressed(step.press));
        frames.push_back(drawn(scene, device));
        if (step.again) {
            frames.push_back(drawn(scene, device));
        }
    }
    return frames;
}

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

TEST_CASE("Dark Legacy's title draws byte for byte what it did",
          "[game][title][title-draw-pin][assets]") {
    Fixture fixture;
    TitleScene scene;
    REQUIRE(scene.open(fixture.device, fixture.context));
    // The glow fades in and turns; one frame is drawn twice, as under the netplay menus. Start
    // opens the menu, Options the scroll (the glow hidden), and Back burns it away to the menu,
    // which Back then closes. Start, Start and Local load the game.
    constexpr s32 kBurnTicks = BurnDialogueScroll::kFrameCount * BurnDialogueScroll::kTicksPerFrame;
    constexpr s32 kAfterFade = kBurnTicks - OptionMenu::kFadeTicks;
    constexpr std::array kSteps{
        Step{30, Press::None},
        Step{29, Press::None},
        Step{1, Press::None},
        Step{4, Press::None},
        Step{36, Press::None, true},
        Step{1, Press::Start},
        Step{1, Press::Down},
        Step{1, Press::Select},
        Step{10, Press::None},
        Step{30, Press::None},
        Step{1, Press::Back},
        Step{15, Press::None},
        Step{OptionMenu::kFadeTicks - 15, Press::None},
        Step{kAfterFade / 2, Press::None},
        Step{kAfterFade - kAfterFade / 2 + 1, Press::None},
        Step{1, Press::Back},
        Step{1, Press::Start},
        Step{1, Press::Select},
        Step{1, Press::Select},
        Step{10, Press::None},
        Step{10, Press::None},
        Step{TitleScene::kLoadingTicks - 21, Press::None},
        Step{1, Press::None},
    };
    constexpr std::array<std::string_view, 26> kPinned{
        "d2eeb1f25efc5d1539bfa9cc1563e8e63e14f62dcff952dca61cba69febdfecb",
        "0 0 ---- 60/0 3c8af9e5cf06fb3a7d98eaf78d6d16d8e5e17621d066bb7ab725f5b24815a698",
        "30 127 ---- 60/0 6259f581e38ab6eebfb784b9e453759b29a6d81f095db213c1f9604ec19fbc03",
        "59 250 ---- 60/0 be685b02c23ba492cb8b84120cdde33389b5bb7fb2764b7599612cfcf8a5ebd9",
        "60 255 ---- 60/0 40b31d9f4022fa128539cd91460ecafefc1170c179fb672a5b580058e65a68fe",
        "64 255 ---- 60/0 31180bb5a251203af3145c798279c0b604681740bcad8f4031d75a84ec97fcfb",
        "100 255 ---- 60/0 71d849185ec3240f3341e46a01e8118c994f7a609efc599e2c46cc3500cc1111",
        "100 255 ---- 60/0 71d849185ec3240f3341e46a01e8118c994f7a609efc599e2c46cc3500cc1111",
        "101 255 M--- 60/0 def2c9ef40e2fa655745f49a04f7e67d7a9f068304d753d044b17078057819ae",
        "102 255 M--- 60/0 decb1752f9649f183abdd8117a7c76947765c19c1675ee648fe7633e10159d3f",
        "103 255 MO-- 60/0 ef7f88959321e539cc72b8692b8d898e94b48a2bfc675af90799679fc76a37a7",
        "113 255 MO-- 60/0 ef48172aa2dad3aa42b11493d41705c3a335776c21bc2ef9c146f0bebc98a483",
        "143 255 MO-- 60/0 8cab3048e71ad490bf35be7d577ba5ff0bc2e048ecf3b577775ba7fe8b005db8",
        "144 255 MOB- 61/0 fef0fb4cebfce5af93efd41a2069d46dea33ee65dcb7e3e0935bfa0d7b940c36",
        "159 255 MOB- 61/1 9d11620d6441c8d3f165a15736c7b89c0b6e68fcf4093acef32284bea4e4ccde",
        "174 255 M-B- 61/2 d2f3bcf627d0191e269aff5715872636f73029c8578f91e39eaa06a1fcc7c03c",
        "180 255 M-B- 61/3 8c948b7f6cbe0fc15778caa3aa84aab7ef84e1abc2c83d7c053cdc18c224f5b9",
        "187 255 M--- 61/3 2b5379e71fa9f7deb0b6ea04856d9a1a6fb1b7efc15181e676a39418ed03193f",
        "188 255 ---- 61/3 68d86f848873fbfaa6f5e5082d551f7906ffd605c959af6ce43078fdbc0b4b3a",
        "189 255 M--- 61/3 29aaa90f31f25a9df4714fe70686919a94e82fb138ac7b61523ce08cdd92671a",
        "190 255 M--- 61/3 601ca1741671628babf1131835f06c43fbc1922890211a52ef570d04736cc3e8",
        "191 255 ---L 61/3 035a4f0e86a5449437ba8dc781d7683f502300ebc343e54b3482947db666e72f",
        "201 40 ---L 61/3 2e02c9dfe93c12186feb5c0cb2e0f7bed2e40e896afe2063c5db5b4baaf9557d",
        "211 20 ---L 61/3 de6789f6c80c2902b447e59fb5e34a0db5516f0b0f2408cb47b6400d81a211af",
        "220 2 ---L 61/3 d971b102cb18ec4c31d56d2d67783b50ccf248b6f2bb4964790d009f0e0cbf07",
        "221 0 ---- 61/3 099c48b32c9170acc2246eaa7f81daa781542c6b5883326f255f5331cc1a3e09",
    };
    checkPinned(walk(scene, fixture.device, kSteps), kPinned);
}

TEST_CASE("Dark Legacy's title fades its glow out as it waits",
          "[game][title][title-draw-pin][assets]") {
    Fixture fixture;
    TitleScene scene;
    REQUIRE(scene.open(fixture.device, fixture.context));
    constexpr s32 kNearIdle = TitleScene::kIdleTicks - 20;
    constexpr std::array kSteps{
        Step{kNearIdle, Press::None},
        Step{10, Press::None},
        Step{9, Press::None},
    };
    constexpr std::array<std::string_view, 5> kPinned{
        "d2eeb1f25efc5d1539bfa9cc1563e8e63e14f62dcff952dca61cba69febdfecb",
        "0 0 ---- 60/0 3c8af9e5cf06fb3a7d98eaf78d6d16d8e5e17621d066bb7ab725f5b24815a698",
        "1780 170 ---- 60/0 e432aedf97e501eafb5e64271b8bce87efeb4fecdd416abc63480490c9782d14",
        "1790 85 ---- 60/0 84bba70417379a23588904e5f893ca5df9b4846b55609bb3f1e91c679f9216d6",
        "1799 8 ---- 60/0 54e4ba5482f4bc3a57e2e93251c9a7505fbf16b5e28544957fb6cc66bb78028a",
    };
    checkPinned(walk(scene, fixture.device, kSteps), kPinned);
}

} // namespace
