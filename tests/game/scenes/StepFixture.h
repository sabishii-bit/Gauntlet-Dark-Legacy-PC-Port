#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/LocalStateHistory.h"
#include "game/scenes/PlayScene.h"

namespace gdl::test {

class StepFixture {
public:
    struct Options {
        s32 seats = 2;
        bool silentMechanic = false;
    };
    struct Turn {
        std::vector<game::ConsoleAction> lines;
        game::PlayScene::Inputs inputs{};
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

    std::vector<std::string> play();
    std::vector<std::string> play(const Turn& turn);
    std::string say(std::string line, u8 seat = 0);
    void idle(s32 ticks);
    void enter();
    bool rewindBefore(u64 tick);

    u64 tick() const { return m_tick; }
    NativeStateDigest::Digest digest();
    NativeStateDigest::Digest digestBefore(std::string_view owner);
    std::vector<Body> bodies() const;
    game::PlayScene& scene() { return m_scene; }
    u32 texturesCreated() const { return m_device.texturesCreated; }

private:
    FakeRenderDevice m_device;
    game::GameConfig m_config;
    StringTable m_strings;
    game::MechanicCatalog m_mechanics;
    game::GameServices m_services;
    f32 m_stopTimeTotal = 0;
    game::LevelWorld m_world;
    game::PlayScene m_scene;
    game::LocalStateHistory<game::PlayScene::LocalSnapshot> m_history;
    u64 m_tick = 0;
};

} // namespace gdl::test
