#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/PlacementReport.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/party/PlayInput.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlaySetBuilder.h"
#include "game/scenes/play/ScriptedAddonPlayMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::PlaySetBuilder;
using test::ScriptedAddonPlayMediator;
using test::StepFixture;
using test::SyntheticStageBuilder;

constexpr s32 kSecond = 10'000;
constexpr s32 kPurse = 100;
constexpr s32 kTreasureWorth = 75;
constexpr std::string_view kTreasureName = "TIN_CUP";
constexpr std::string_view kTypedTreasure = "spawn item TIN_CUP";

std::vector<PartyMember> adventurer() {
    CharacterSave save;
    save.name = "TESTER";
    save.gold = kPurse;
    save.progress().health = 4'000;
    save.progress().inventory.potions = {1, 1};
    return {{.player = 0, .save = std::move(save), .slot = 0}};
}

void writeTreasure(const std::filesystem::path& root) {
    writeTextFile(root / SyntheticStageBuilder::levelRef().directory / "world.json",
                  std::format(R"({{
      "objects":[{{"name":"FLOOR","position":[0,0,0],"next":-1,"flags":4}}],
      "itemInfos":[{{"type":1,"subtype":1,"name":"{}","value":{},"radius":1,"height":1}}],
      "bounds":{{"min":[-400,-10,-400],"max":[400,50,400]}}}})",
                              kTreasureName, kTreasureWorth));
    const auto items = root / "ITEMS/LEVELT";
    std::filesystem::create_directories(items.parent_path());
    std::filesystem::copy(root / "WEAPONS", items);
    writeTextFile(items / "animations.json", std::format(R"({{"trees":[
      {{"name":"{}","nodes":[{{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}}],
       "sequences":[{{"name":"READY","frames":4,"frameRate":30}}]}}]}})",
                                                         kTreasureName));
}

void writeCaster(const std::filesystem::path& root) {
    const auto movements = root / "PLAYERS/WAR/ANIM";
    const auto costume = root / "PLAYERS/WAR/YEL";
    std::filesystem::create_directories(movements);
    std::filesystem::copy(root / "WEAPONS", costume);
    writeTextFile(costume / "animations.json", R"({"trees":[{"name":"WAR_YEL",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[]}]})");
    writeTextFile(movements / "animations.json", R"({"trees":[{"name":"WAR",
      "nodes":[{"name":"BODY","parent":-1,"position":[0,0,0]}],"sequences":[
      {"name":"READY","frames":4,"frameRate":30},
      {"name":"START","frames":4,"frameRate":30,"repeats":false},
      {"name":"WALK1","frames":4,"frameRate":30},
      {"name":"RUN1","frames":4,"frameRate":30},
      {"name":"MAGICS","frames":4,"frameRate":30,"repeats":false},
      {"name":"MAGICR","frames":4,"frameRate":30,"repeats":false}]}]})");
}

std::unique_ptr<StepFixture> sceneFor(std::string_view scratchName, std::vector<PartyMember> party,
                                      ScriptedAddonPlayMediator* addons) {
    const auto root = SyntheticStageBuilder(scratchName).everything().realm().root();
    writeTreasure(root);
    writeCaster(root);
    StepFixture::Options options{.play = FixturePlay::Offline, .party = std::move(party)};
    options.links.addons = addons;
    return std::make_unique<StepFixture>(root, options);
}

void playInput(StepFixture& fixture, const PlayInput& input, s32 ticks) {
    StepFixture::Turn turn;
    turn.inputs.at(0) = input;
    for (s32 tick = 0; tick < ticks; ++tick) {
        fixture.play(turn);
    }
}

void slayAndWalkOn(StepFixture& fixture) {
    constexpr s32 kTicksOfAWalk = 60;
    PlayInput magic;
    magic.usePotion = true;
    PlayInput walk;
    walk.move = {.direction = {0, 1}, .magnitude = 1};
    fixture.enter();
    REQUIRE(fixture.bodies().size() == 1);
    playInput(fixture, magic, 1);
    fixture.idle(kTicksOfAWalk);
    REQUIRE(fixture.bodies().empty());
    playInput(fixture, walk, kTicksOfAWalk);
}

class SavedCharacter {
public:
    SavedCharacter(StepFixture& fixture, std::string_view scratchName) {
        REQUIRE(m_slots.open(test::scratchDirectory(scratchName), 1));
        REQUIRE(saveParty(m_slots, fixture.scene().party()) == 1);
    }

    std::string bytes() const { return readTextFile(m_slots.path(0)); }
    CharacterSave loaded() const {
        const std::optional<CharacterSave> save = m_slots.load(0);
        REQUIRE(save);
        return *save;
    }

private:
    SaveSlots m_slots;
};

StageListEntry sixAhead(std::string_view id, u8 thing) {
    StageListEntry entry = PlaySetBuilder::arrival(id, thing);
    entry.point = {0, 0, 60'000};
    entry.yaw = 1'800'000;
    return entry;
}

TEST_CASE("a list with nothing due leaves the saved character as it was byte for byte",
          "[game][play-scene][step-fixture][stage-list]") {
    StageListEntry walker = sixAhead("much-later", PlaySetBuilder::kWalker);
    walker.after = 7'200 * kSecond;
    StageListEntry treasure = sixAhead("much-later-too", PlaySetBuilder::kTreasure);
    treasure.after = 7'200 * kSecond;
    const auto savedWith = [](ScriptedAddonPlayMediator* addons) {
        const auto fixture = sceneFor("stage-list-idle", adventurer(), addons);
        CHECK(fixture->say("spawn enemy gru 1 1") == "Spawned 1 GRU at tier 1");
        CHECK(fixture->say(std::string(kTypedTreasure)) == "Dropped TIN_CUP");
        slayAndWalkOn(*fixture);
        return SavedCharacter(*fixture, "stage-list-idle-saves");
    };
    const SavedCharacter plain = savedWith(nullptr);
    const std::string bytes = plain.bytes();
    CHECK(plain.loaded().experience() > 0);
    CHECK(plain.loaded().gold == kPurse + kTreasureWorth);

    ScriptedAddonPlayMediator empty;
    empty.set = PlaySetBuilder().build();
    CHECK(savedWith(&empty).bytes() == bytes);
    ScriptedAddonPlayMediator idle;
    idle.set = PlaySetBuilder().addon(1, {walker, treasure}).build();
    CHECK(savedWith(&idle).bytes() == bytes);
    CHECK(idle.openedStages == std::vector{true});
    CHECK(idle.notes.empty());
    CHECK(idle.findings.empty());
}

TEST_CASE("a body of a list is worth what a typed one is",
          "[game][play-scene][step-fixture][stage-list]") {
    const u8 tier = GENERATE(u8{1}, u8{2}, u8{3});
    CAPTURE(tier);
    struct Reward {
        std::vector<StepFixture::Body> bodies;
        s32 experience = 0;
        s32 gold = 0;
        std::array<s32, 3> gains{};
        bool operator==(const Reward&) const = default;
    };
    const auto rewardOf = [](StepFixture& fixture) {
        const std::vector<StepFixture::Body> bodies = fixture.bodies();
        slayAndWalkOn(fixture);
        const CharacterSave save = fixture.scene().party().front().save;
        return Reward{.bodies = bodies,
                      .experience = save.experience(),
                      .gold = save.gold,
                      .gains = fixture.scene().levelResults().front().totals};
    };
    const auto typed = sceneFor("stage-list-typed-worth", adventurer(), nullptr);
    CHECK(typed->say(std::format("spawn enemy gru {} 1", tier)) ==
          std::format("Spawned 1 GRU at tier {}", tier));
    const Reward expected = rewardOf(*typed);
    REQUIRE(expected.bodies.size() == 1);
    CHECK(expected.bodies.front().tier == tier);
    CHECK(expected.experience > 0);
    CHECK(expected.gains.at(1) == 1);

    StageListEntry walker = sixAhead("walker", PlaySetBuilder::kWalker);
    walker.tier = tier;
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder().addon(1, {walker}).build();
    const auto listed = sceneFor("stage-list-listed-worth", adventurer(), &addons);
    listed->play();
    CHECK(rewardOf(*listed) == expected);
    CHECK(addons.notes.size() == 1);
}

TEST_CASE("a character that lived through a list saves and loads as after typed lines",
          "[game][play-scene][step-fixture][stage-list]") {
    const auto typed = sceneFor("stage-list-typed-save", adventurer(), nullptr);
    CHECK(typed->say("spawn enemy gru 2 1") == "Spawned 1 GRU at tier 2");
    CHECK(typed->say(std::string(kTypedTreasure)) == "Dropped TIN_CUP");
    slayAndWalkOn(*typed);
    const SavedCharacter expected(*typed, "stage-list-typed-saves");

    StageListEntry walker = sixAhead("walker", PlaySetBuilder::kWalker);
    walker.tier = 2;
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder()
                     .addon(1, {walker, sixAhead("treasure", PlaySetBuilder::kTreasure)})
                     .build();
    const auto listed = sceneFor("stage-list-listed-save", adventurer(), &addons);
    listed->idle(2);
    slayAndWalkOn(*listed);
    REQUIRE(addons.notes.size() == 2);
    CHECK(addons.notes.back().word == PlacementWord::Placed);
    CHECK(addons.findings.empty());
    const SavedCharacter saved(*listed, "stage-list-listed-saves");
    CHECK(saved.bytes() == expected.bytes());

    const CharacterSave character = saved.loaded();
    CHECK(character.gold == kPurse + kTreasureWorth);
    CHECK(character.experience() > 0);
    const auto without =
        sceneFor("stage-list-later-game", {{.player = 0, .save = character, .slot = 0}}, nullptr);
    REQUIRE(without->scene().liveSave(0) != nullptr);
    CHECK(*without->scene().liveSave(0) == character);
    without->enter();
    CHECK(without->bodies().empty());
    CHECK(SavedCharacter(*without, "stage-list-later-saves").loaded().experience() ==
          character.experience());
}

} // namespace
