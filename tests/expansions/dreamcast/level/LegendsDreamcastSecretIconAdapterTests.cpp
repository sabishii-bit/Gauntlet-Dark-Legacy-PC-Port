#include <array>
#include <cmath>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/level/LegendsDreamcastSecretIconAdapter.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

std::vector<u8> secretWorld() {
    const usize levels = 64;
    const std::array<std::string_view, 2> codes{"S1", "S3"};
    const usize directory = levels + codes.size() * 144;
    std::vector<u8> bytes(directory + 24);
    const auto word = [&](usize at, u32 value) {
        for (u32 byte = 0; byte < 4; ++byte) {
            bytes[at + byte] = static_cast<u8>(value >> (byte * 8));
        }
    };
    word(0, static_cast<u32>(directory));
    word(4, 2);
    word(8, 12);
    word(directory, 0x57524c44);
    word(directory + 4, 8);
    word(directory + 8, 1);
    word(directory + 12, 0x4c45564c);
    word(directory + 16, static_cast<u32>(levels));
    word(directory + 20, static_cast<u32>(codes.size()));
    for (usize i = 0; i < codes.size(); ++i) {
        const usize at = levels + i * 144;
        word(at, 4);
        bytes[at + 8] = static_cast<u8>(codes[i][0]);
        bytes[at + 9] = static_cast<u8>(codes[i][1]);
        bytes[at + 12] = 40;
    }
    return bytes;
}

formats::ItemInfoRecord iconInfo() {
    formats::ItemInfoRecord info;
    info.type = 9;
    info.subtype = 50;
    info.radius = 1;
    return info;
}

formats::ItemInstanceRecord iconAt(Vec3 position, u8 letter, u8 number) {
    formats::ItemInstanceRecord instance;
    instance.position = position;
    instance.minPlayers = 1;
    instance.params[4] = letter;
    instance.params[5] = number;
    return instance;
}

LegendsPortalVisitor visitor(u8 player, Vec3 position, bool alive = true) {
    return {.player = player, .position = position, .alive = alive};
}

TEST_CASE("A Dreamcast secret icon names its coin room in either letter case",
          "[legends][coin-room][dreamcast]") {
    LegendsDreamcastPortalPolicy policy;
    policy.addWorld(secretWorld());
    const auto upper = LegendsDreamcastSecretIconAdapter::of(
        iconInfo(), iconAt({1, 2, 3}, 'S', '3'), 304, 7, policy);
    REQUIRE(upper);
    CHECK(upper->map() == "levels3");
    CHECK(upper->nativeIndex() == 304);
    CHECK(upper->figure() == 7);
    CHECK(upper->position() == Vec3{1, 2, 3});
    const auto lower =
        LegendsDreamcastSecretIconAdapter::of(iconInfo(), iconAt({}, 's', '1'), 17, 0, policy);
    REQUIRE(lower);
    CHECK(lower->map() == "levels1");
    CHECK_FALSE(
        LegendsDreamcastSecretIconAdapter::of(iconInfo(), iconAt({}, 'S', '2'), 0, 0, policy));
    CHECK_FALSE(
        LegendsDreamcastSecretIconAdapter::of(iconInfo(), iconAt({}, 'A', '1'), 0, 0, policy));
    auto exit = iconInfo();
    exit.subtype = 0;
    CHECK_FALSE(LegendsDreamcastSecretIconAdapter::of(exit, iconAt({}, 'S', '1'), 0, 0, policy));
    auto scripted = iconAt({}, 'S', '1');
    scripted.params[0] = 1;
    CHECK_FALSE(LegendsDreamcastSecretIconAdapter::of(iconInfo(), scripted, 0, 0, policy));
}

TEST_CASE("The first living player touching a Dreamcast secret icon sends the party, once",
          "[legends][coin-room][dreamcast]") {
    LegendsDreamcastPortalPolicy policy;
    policy.addWorld(secretWorld());
    auto icon = LegendsDreamcastSecretIconAdapter::of(iconInfo(), iconAt({10, 0, 10}, 'S', '3'), 1,
                                                      0, policy);
    REQUIRE(icon);
    const std::array far{visitor(0, {20, 0, 20}), visitor(1, {10, 5, 10})};
    CHECK_FALSE(icon->touch(far));
    CHECK_FALSE(icon->used());
    const std::array ghost{visitor(2, {10, 0, 10}, false)};
    CHECK_FALSE(icon->touch(ghost));
    const std::array unseated{visitor(LegendsPortalVisitor::kSeats, {10, 0, 10})};
    CHECK_FALSE(icon->touch(unseated));
    CHECK_FALSE(icon->used());
    const std::array touching{visitor(3, {10.5f, 0, 10}), visitor(1, {11, 1, 10}),
                              visitor(0, {30, 0, 30})};
    CHECK(icon->touch(touching) == u8{1});
    CHECK(icon->used());
    CHECK_FALSE(icon->touch(touching));
}

TEST_CASE("A Dreamcast secret icon is touched as far over or under it as an exit is",
          "[legends][coin-room][dreamcast]") {
    LegendsDreamcastPortalPolicy policy;
    policy.addWorld(secretWorld());
    const auto placed = LegendsDreamcastSecretIconAdapter::of(
        iconInfo(), iconAt({10, 0, 10}, 'S', '3'), 1, 0, policy);
    REQUIRE(placed);
    const LegendsDreamcastPortal exit{.nativeIndex = 1,
                                      .map = "levels3",
                                      .position = {10, 0, 10},
                                      .radius = iconInfo().radius,
                                      .minimumPlayers = 1};
    for (const f32 height : {LegendsDreamcastPortal::kReach, -LegendsDreamcastPortal::kReach,
                             LegendsDreamcastPortal::kReach + .1f}) {
        CAPTURE(height);
        auto icon = *placed;
        const std::array over{visitor(0, {10, height, 10})};
        const bool touched = icon.touch(over).has_value();
        CHECK(touched == touchesDreamcastPortal(exit, Vec3{10, height, 10}, over[0].radius, 1));
        CHECK(touched == (std::abs(height) <= LegendsDreamcastPortal::kReach));
    }
}

TEST_CASE("Five Dreamcast levels hold a secret icon into their coin room",
          "[legends][coin-room][dreamcast][assets]") {
    const auto levels =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels";
    if (!std::filesystem::is_directory(levels)) {
        SKIP("Dreamcast Legends extraction unavailable");
    }
    struct Entrance {
        std::string_view source;
        u32 nativeIndex;
        std::string_view room;
        Vec3 position;
    };
    constexpr std::array<Entrance, 5> kEntrances{
        {{"levela3", 304, "levels3", {66.6f, 62.4f, 76.4f}},
         {"levelb5", 94, "levels4", {-39.7f, -15.2f, -65.7f}},
         {"levelc3", 17, "levels1", {-31.7f, 122.7f, -3.6f}},
         {"leveld3", 398, "levels2", {-126.5f, 59.9f, 50.0f}},
         {"levelh6", 19, "levels5", {-177.5f, 7.9f, -76.8f}}}};
    for (const auto& entrance : kEntrances) {
        CAPTURE(entrance.source);
        const auto directory = levels / entrance.source;
        const AssetLocator files{directory};
        auto map = formats::LegendsMap::parseDreamcast(readFile(*files.find("worlds.rom")),
                                                       readFile(*files.find("objects.rom")));
        test::FakeRenderDevice device;
        const auto scene =
            LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map, 1);
        REQUIRE(scene->secretIcons().size() == 1);
        const auto& icon = scene->secretIcons().front();
        CHECK(icon.nativeIndex() == entrance.nativeIndex);
        CHECK(icon.map() == entrance.room);
        CHECK(icon.position().x == Approx(entrance.position.x).margin(.1));
        CHECK(icon.position().z == Approx(entrance.position.z).margin(.1));
    }
}
} // namespace
