#include <array>
#include <filesystem>
#include <limits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "expansions/n64/level/LegendsDebrisStrategy.h"
#include "expansions/n64/level/LegendsWorldMotion.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

TEST_CASE("N64 contact rubble drops before gravity and only loose panels tumble",
          "[legends][falling]") {
    Mt19937 random{123};
    const Vec3 anchor{7, 8, 9};
    const LegendsDebrisStrategy fall{anchor, LegendsDebrisStrategy::Motion::Fall, random};
    const LegendsDebrisStrategy sink{anchor, LegendsDebrisStrategy::Motion::Sink, random};
    constexpr f64 kStep = 1.0 / 30;
    CHECK(fall.sample(kStep, 0, -1).height == 0);
    const auto pose = fall.sample(2 * kStep, kStep, -1);
    CHECK(pose.height == Approx(-128.0 / 900).margin(.00001));
    CHECK(fall.sample(2 * kStep, kStep, .5f).height == Approx(pose.height / 2));
    CHECK(pose.rotation != Quat{1, 0, 0, 0});
    const auto descent = sink.sample(2 * kStep, kStep, -1);
    CHECK(descent.height == pose.height);
    CHECK(descent.rotation == Quat{1, 0, 0, 0});
    const Vec3 pivot{fall.transform(2 * kStep, kStep, -1) * Vec4{anchor, 1}};
    CHECK(glm::distance(pivot, anchor + Vec3{0, pose.height, 0}) < .00001f);
}

TEST_CASE("N64 contact pieces use the native radius and lift without recruiting shot walls or "
          "Skorne debris",
          "[legends][falling]") {
    formats::LegendsMap map;
    auto& panel = map.objects.emplace_back();
    panel.flags = 0x48001401;
    panel.name = "ROCKSINK_R10_U15#0";
    panel.transform = glm::translate(Mat4{1}, Vec3{-27, -4, 34});
    map.objects.emplace_back().flags = 0x48001201;
    map.objects.emplace_back().flags = 0x08005101;
    LegendsWorldMotion motion{map, {}};
    const auto approach = [&](LegendsPortalVisitor visitor) {
        motion.touch(std::array{visitor, visitor});
        return motion.takeSounds().size();
    };
    CHECK(approach({0, {0, 0, 0}}) == 0);
    CHECK(approach({0, {-27, -4, 34}}) == 0);
    CHECK(approach({0, {-27, 21.01f, 34}}) == 0);
    CHECK(approach({0, {-27, 11, 34}, false}) == 0);
    CHECK(approach({4, {-27, 11, 34}}) == 0);
    CHECK(approach({0, {-27, 11, 34}, true, std::numeric_limits<f32>::infinity()}) == 0);
    CHECK(approach({0, {-16, 11, 34}, true, 1}) == 0);
    CHECK(approach({3, {-16.1f, 21, 34}, true, 1}) == 1);
    CHECK(approach({1, {-27, 11, 34}}) == 0);
    motion.update(2.5f);
    CHECK_FALSE(motion.visible(0));
    CHECK(motion.visible(1));
    CHECK(motion.visible(2));
    CHECK(approach({0, {-27, 11, 34}}) == 0);
}

TEST_CASE("N64 maps release every authored contact panel independently of pressure switches",
          "[legends][falling][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/n64/extracted/levels";
    if (!std::filesystem::is_regular_file(root / "hell1/worlds.wad")) {
        SKIP("N64 Legends extraction is not installed");
    }
    constexpr std::array kMaps{"battle1", "battle2", "battle3", "hell1", "hell2",  "ice1",
                               "ice2",    "ice3",    "ice4",    "ice5",  "mount3", "mount5"};
    usize total = 0;
    for (const auto* level : kMaps) {
        CAPTURE(level);
        const auto directory = root / level;
        const auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"),
                                                       readFile(directory / "objects.wad"));
        LegendsWorldMotion motion{map, {}};
        usize count = 0;
        for (const auto& object : map.objects) {
            if (object.name.starts_with("ROCKFALL") ||
                object.name.find("ROCKSINK") != std::string::npos) {
                ++count;
                motion.touch(std::array{LegendsPortalVisitor{
                    0, Vec3{object.transform[3]} - Vec3{0, 5, 0}, true, 1, 25}});
            }
        }
        REQUIRE(count > 0);
        CHECK(motion.takeSounds().size() == count);
        motion.update(3);
        for (usize i = 0; i < map.objects.size(); ++i) {
            const auto& name = map.objects[i].name;
            CHECK(motion.visible(i) ==
                  (!name.starts_with("ROCKFALL") && name.find("ROCKSINK") == std::string::npos));
        }
        total += count;
    }
    CHECK(total == 79);
}

}
