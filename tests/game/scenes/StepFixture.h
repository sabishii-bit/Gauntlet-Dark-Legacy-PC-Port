#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "game/addons/play/PlacementReport.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/LocalStateHistory.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace gdl::test {

enum class FixturePlay : u8 { Shared, Offline };

class StepFixture {
public:
    struct Options {
        s32 seats = 2;
        bool silentMechanic = false;
        FixturePlay play = FixturePlay::Shared;
        u32 tickRate = 60;
        std::optional<game::GameConfig> config = std::nullopt;
        std::string stage{SyntheticStageBuilder::kStage};
        std::optional<std::vector<game::PartyMember>> party = std::nullopt;
        game::PlayScene::Links links{};
    };
    struct Turn {
        std::vector<game::ConsoleAction> lines;
        game::PlayScene::Inputs inputs{};
        s32 ticks = 1;
    };
    struct Body {
        s32 kind = 0;
        s32 tier = 0;
        Vec3 position{0};
        f32 health = 0;
        bool operator==(const Body&) const = default;
    };

    explicit StepFixture(const std::filesystem::path& root);
    StepFixture(const std::filesystem::path& root, const Options& options);
    void reopen();

    std::vector<std::string> play();
    std::vector<std::string> play(const Turn& turn);
    std::string say(std::string line, u8 seat = 0);
    void idle(s32 ticks);
    void enter();
    bool rewindBefore(u64 tick);
    s32 fillPool(s32 free);

    u64 tick() const { return m_tick; }
    NativeStateDigest::Digest digest();
    NativeStateDigest::Digest digestBefore(std::string_view owner);
    std::vector<Body> bodies() const;
    const std::vector<game::PlacementReport>& reports() const { return m_reports; }
    game::PlayScene& scene() { return m_scene; }
    u32 texturesCreated() const { return m_device.texturesCreated; }

private:
    game::LevelRef stageNamed(const std::filesystem::path& root, std::string_view name);
    game::PlayScene::LocalStep stepShared(const Turn& turn);
    game::PlayScene::LocalStep stepOffline(const Turn& turn);
    f64 secondsOf(const Turn& turn) const;
    s32 freeSlots() const;

    FixturePlay m_play;
    FakeRenderDevice m_device;
    game::GameConfig m_config;
    StringTable m_strings;
    game::MechanicCatalog m_mechanics;
    game::LevelCatalog m_levels;
    game::GameServices m_services;
    f32 m_stopTimeTotal = 0;
    std::vector<game::PartyMember> m_party;
    game::PlayScene::Links m_links;
    game::LevelWorld m_world;
    game::PlayScene m_scene;
    game::LocalStateHistory<game::PlayScene::LocalSnapshot> m_history;
    u64 m_tick = 0;
    std::vector<game::PlacementReport> m_reports;
};

} // namespace gdl::test
