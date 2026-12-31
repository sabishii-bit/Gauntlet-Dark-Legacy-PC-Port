#include "game/scenes/PlacementStageFixture.h"

#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "fixtures/NativeSoundBank.h"
#include "game/characters/CharacterSave.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/EnemyKinds.h"
#include "game/level/LevelCatalog.h"
#include "game/party/PlayerRuntime.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace gdl::test {
namespace {

constexpr std::array<s32, 4> kTempleBroodKinds{game::enemy_type::kIce, game::enemy_type::kImp,
                                               game::enemy_type::kPlague,
                                               game::enemy_type::kZombie};

void writeItems(const std::filesystem::path& root, std::string_view folder) {
    std::filesystem::create_directories(root / "ITEMS");
    std::filesystem::copy(root / "WEAPONS", root / folder);
    writeTextFile(root / folder / "animations.json", std::format(R"({{"trees":[
      {{"name":"{}","nodes":[{{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}}],
       "sequences":[{{"name":"READY","frames":4,"frameRate":30}}]}}]}})",
                                                                 PlacementStageFixture::kPickup));
}

void writeTempleBrood(const std::filesystem::path& root) {
    const auto grunt = root / "MONSTERS/GRU";
    const std::string trees = readTextFile(grunt / "animations.json");
    constexpr std::string_view kTree = "GRU1";
    for (const s32 kind : kTempleBroodKinds) {
        const auto& species = game::enemyKind(kind);
        const auto folder = root / "MONSTERS" / species.name;
        std::filesystem::copy(grunt, folder);
        std::string renamed = trees;
        renamed.replace(renamed.find(kTree), kTree.size(), std::format("{}1", species.prefix));
        writeTextFile(folder / "animations.json", renamed);
    }
}

struct GreatOne {
    std::string_view name;
    game::CombatantKind kind = game::CombatantKind::Unknown;
    std::string_view costume;
};

void writeGreatOnes(const std::filesystem::path& root) {
    constexpr std::array kGreatOnes{GreatOne{"GOLEM", game::CombatantKind::Golem, "LEVELG"},
                                    GreatOne{"GENERAL", game::CombatantKind::General, "LEVELG"},
                                    GreatOne{"GAR_LION", game::CombatantKind::Gargoyle, ""}};
    std::filesystem::create_directories(root / "critter");
    for (const GreatOne& great : kGreatOnes) {
        const auto family = root / "MONSTERS" / great.name;
        std::filesystem::create_directories(family);
        std::filesystem::copy(root / "WEAPONS",
                              great.costume.empty() ? family : family / great.costume);
        writeTextFile(root / "critter" / std::format("{}.json", great.name),
                      std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"{}","type":{}}}],
      "types":[{{"moveCount":1,"maxHealth":100,"radius":1}}],
      "moves":[{{"name":"READY","anim":"READY","type":32}}]}})",
                                  great.name, static_cast<s32>(great.kind)));
    }
}

void writeLenders(const std::filesystem::path& root) {
    std::filesystem::create_directories(root / "wdata");
    writeTextFile(root / "wdata/TOWN.json", R"({"realm":7,"prefix":"levelG",
      "levels":[{"name":"G1","audioIndex":0}],"audio":[{"bank":"LENT"}]})");
    writeTextFile(root / "wdata/TEMPLE.json",
                  R"({"realm":5,"prefix":"levelE","levels":[{"name":"E1"}]})");
    writeTextFile(root / "wdata/UNDER.json",
                  R"({"realm":6,"prefix":"levelF","levels":[{"name":"F1"}]})");
    const std::array<NativeSoundSample, 1> samples{{{48000, {0, 0, 0, 0}}}};
    writeNativeSoundBank(root / "audio/LENT",
                         R"({"sounds":[{"index":0,"name":"S_LENT","id":0,"duration":-1,
        "volume":127,"duck":0,"priority":0,
        "sequence":[{"sample":0,"loopStart":false,"loopBack":false}]}]})",
                         samples);
    const auto town = root / "LEVELS/LEVELG1";
    std::filesystem::copy(root / "WEAPONS", town);
    writeTextFile(town / "world.json", std::format(R"({{"objects":[
      {{"name":"{}","position":[0,0,0],"next":-1}}],
      "bounds":{{"min":[-1,-1,-1],"max":[1,1,1]}}}})",
                                                   PlacementStageFixture::kLentObject));
}

std::filesystem::path writtenStage(std::string_view scratchName) {
    const auto root = SyntheticStageBuilder(scratchName).everything().root();
    writeTextFile(root / SyntheticStageBuilder::levelRef().directory / "world.json",
                  std::format(R"({{
      "objects":[{{"name":"FLOOR","position":[0,0,0],"next":-1,"flags":4}}],
      "itemInfos":[{{"type":1,"name":"{}","radius":1,"height":1}},
                   {{"type":1,"name":"{}","radius":1,"height":1}}],
      "bounds":{{"min":[-400,-10,-400],"max":[400,50,400]}}}})",
                              PlacementStageFixture::kPickup,
                              PlacementStageFixture::kFigurelessPickup));
    writeItems(root, "ITEMS/STAGE");
    writeItems(root, "ITEMS/LEVELE");
    writeTempleBrood(root);
    writeGreatOnes(root);
    writeLenders(root);
    return root;
}

} // namespace

PlacementStageFixture::PlacementStageFixture(std::string_view scratchName)
    : m_root(writtenStage(scratchName)) {
    REQUIRE(m_catalog.load(m_root));
    m_services.config = &m_config;
    m_services.levels = &m_catalog;
    m_services.unpackedRoot = m_root;
    game::LevelRef level = SyntheticStageBuilder::levelRef();
    level.items = "ITEMS/STAGE";
    REQUIRE(parts.world.load(m_device, m_root, level));
    parts.session.bindServices(m_services);
    parts.session.connect(&parts.world, &m_device);
    parts.party.connectLevel(&parts.world, &m_device);
    parts.combat.connectLevel(&parts.world, &m_device);
    parts.console.connectLevel(&parts.world, &m_device);
    parts.combat.prepareArena(m_device, parts.world, m_services, 1);
    parts.session.markOpen();
}

void PlacementStageFixture::seat(s32 seat, const Vec3& position, f32 yaw) {
    game::PlayerRuntime player;
    player.actor.spawn(seat, game::CharacterSave{}, nullptr, position, yaw);
    parts.party.addMember(std::move(player));
}

game::ConsoleStageFacade PlacementStageFixture::stage(game::PlayOutputFacade::ConsolePlay play) {
    return {parts.session, parts.party,     parts.combat, parts.console,
            parts.cameras, parts.encounter, parts.travel, play};
}

game::LevelRef PlacementStageFixture::lender(std::string_view name) const {
    const std::optional<game::LevelRef> level = m_catalog.byName(name);
    REQUIRE(level);
    return *level;
}

} // namespace gdl::test
