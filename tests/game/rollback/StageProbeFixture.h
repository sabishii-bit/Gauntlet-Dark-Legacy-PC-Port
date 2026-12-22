#pragma once

#include <filesystem>
#include <memory>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/context/GameServices.h"
#include "game/rollback/ProbeOptionsBuilder.h"

namespace gdl::test {
struct StageProbeFixture {
    FakeRenderDevice device;
    game::GameConfig config;
    game::LevelCatalog levels;
    StringTable strings;
    AudioMixer mixer{48000};
    SoundPlayer sounds{mixer};
    game::GameServices services;
    ProbeOptions options;
    nlohmann::json identity{{"assets", "test-assets"},
                            {"data", "test-data"},
                            {"config", "test-config"},
                            {"runtime", "test-runtime"}};

    explicit StageProbeFixture(std::string_view name) {
        options.assets =
            assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
        options.data = dataDirectory();
        options.record = scratchDirectory(name);
        options.ticks = 150;
        REQUIRE(levels.load(options.assets));
        REQUIRE(strings.load(options.data / "text", "en"));
        config.timing.tickRate = 60;
        device.recordDraws = false;
        services.config = &config;
        services.levels = &levels;
        services.strings = &strings;
        services.sounds = &sounds;
        services.unpackedRoot = options.assets;
    }
};
}
