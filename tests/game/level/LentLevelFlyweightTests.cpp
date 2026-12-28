#include <filesystem>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/level/LentLevelFlyweight.h"
#include "game/level/LevelCatalog.h"

namespace {
using namespace gdl;
using namespace gdl::game;

LevelRef lentLevel() {
    LevelRef level;
    level.realm = "TOWN";
    level.name = "G1";
    level.directory = "LEVELS/LEVELG1";
    return level;
}

void writeData(const std::filesystem::path& root, std::string_view enemies) {
    std::filesystem::create_directories(root / "wdata");
    writeTextFile(root / lentLevel().worldDataFile(),
                  std::string{R"({"levels":[{"name":"G1","maxEnemies":)"}.append(enemies) + "}]}");
}

void writeLayout(const std::filesystem::path& root, std::string_view object) {
    std::filesystem::create_directories(root / lentLevel().directory);
    writeTextFile(root / lentLevel().directory / "world.json",
                  std::string{R"({"objects":[{"name":")"}.append(object) +
                      R"(","position":[1,2,3]}],"locators":[]})");
}

TEST_CASE("A lent level is read from its files once, until the store is cleared", "[lent-level]") {
    const auto root = test::scratchDirectory("lent-level-once");
    writeData(root, "7");
    writeLayout(root, "WALL");
    LentLevelFlyweight lent;
    const WorldData* data = lent.data(root, lentLevel());
    const WorldLayout* layout = lent.layout(root, lentLevel());
    REQUIRE(data != nullptr);
    REQUIRE(layout != nullptr);

    std::filesystem::remove(root / lentLevel().worldDataFile());
    std::filesystem::remove(root / lentLevel().directory / "world.json");

    REQUIRE(lent.data(root, lentLevel()) == data);
    REQUIRE(lent.layout(root, lentLevel()) == layout);
    REQUIRE(data->level("G1") != nullptr);
    CHECK(data->level("G1")->maxEnemies == 7);
    REQUIRE(layout->objects().size() == 1);
    CHECK(layout->objects().front().name == "WALL");

    lent.clear();
    CHECK(lent.data(root, lentLevel()) == nullptr);
    CHECK(lent.layout(root, lentLevel()) == nullptr);
}

TEST_CASE("A level that could not be read is asked for again", "[lent-level]") {
    const auto root = test::scratchDirectory("lent-level-again");
    LentLevelFlyweight lent;
    CHECK(lent.data(root, lentLevel()) == nullptr);
    CHECK(lent.layout(root, lentLevel()) == nullptr);

    writeData(root, "9");
    writeLayout(root, "FLOOR");

    const WorldData* data = lent.data(root, lentLevel());
    const WorldLayout* layout = lent.layout(root, lentLevel());
    REQUIRE(data != nullptr);
    REQUIRE(layout != nullptr);
    REQUIRE(data->level("G1") != nullptr);
    CHECK(data->level("G1")->maxEnemies == 9);
    REQUIRE(layout->objects().size() == 1);
    CHECK(layout->objects().front().name == "FLOOR");
}

TEST_CASE("Levels of one realm share its data and keep their own layouts", "[lent-level]") {
    const auto root = test::scratchDirectory("lent-level-realm");
    writeData(root, "7");
    writeLayout(root, "WALL");
    LevelRef neighbour = lentLevel();
    neighbour.name = "G2";
    neighbour.directory = "LEVELS/LEVELG2";
    std::filesystem::create_directories(root / neighbour.directory);
    writeTextFile(root / neighbour.directory / "world.json",
                  R"({"objects":[{"name":"GATE","position":[0,0,0]}],"locators":[]})");

    LentLevelFlyweight lent;
    const WorldData* data = lent.data(root, lentLevel());
    const WorldLayout* layout = lent.layout(root, lentLevel());
    REQUIRE(data != nullptr);
    REQUIRE(layout != nullptr);
    CHECK(lent.data(root, neighbour) == data);
    const WorldLayout* other = lent.layout(root, neighbour);
    REQUIRE(other != nullptr);
    CHECK(other->objects().front().name == "GATE");
    CHECK(layout->objects().front().name == "WALL");
}
}
