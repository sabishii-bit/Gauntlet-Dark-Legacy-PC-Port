#include "game/rollback/LoadTimingCommand.h"

#include <chrono>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "game/characters/ClassData.h"
#include "game/characters/Progression.h"
#include "game/party/PlayerFigure.h"

namespace gdl::test {
using namespace game;
namespace {
constexpr s32 kLevelsPerTier = 10;

s32 highestTier(const std::filesystem::path& assets, CharacterSave save) {
    const auto base = PlayerFigure::costumeDirectory(assets, save);
    for (s32 level = kMaxLevel; level >= kLevelsPerTier; level -= kLevelsPerTier) {
        save.progress().experience = levelExperience(level);
        if (PlayerFigure::costumeDirectory(assets, save) != base) {
            return level;
        }
    }
    return kMaxLevel;
}

LoadTimingCommand::Sample singleLoad(const std::filesystem::path& assets, CharacterSave& save,
                                     s32 level) {
    using Clock = std::chrono::steady_clock;
    save.progress().experience = levelExperience(level);
    FakeRenderDevice device;
    device.recordDraws = false;
    device.logCreatedTextures = true;
    const auto start = Clock::now();
    const auto figure = PlayerFigure::load(device, assets, save);
    const auto duration = std::chrono::duration<f64, std::milli>(Clock::now() - start);
    usize bytes = 0;
    for (const auto& texture : device.createdTextures) {
        bytes += texture.pixels.size();
    }
    return {save.character,
            save.color,
            level,
            figure != nullptr,
            duration.count(),
            device.createdTextures.size(),
            bytes};
}
}

std::vector<LoadTimingCommand::Sample>
LoadTimingCommand::measure(const std::filesystem::path& assets) {
    std::vector<Sample> samples;
    for (s32 character = 0; character < kClassCount; ++character) {
        for (s32 color = 0; color < kColorCount; ++color) {
            CharacterSave save;
            save.name = "PROBE";
            save.character = character;
            save.color = color;
            samples.push_back(singleLoad(assets, save, 1));
            samples.push_back(singleLoad(assets, save, highestTier(assets, save)));
        }
    }
    return samples;
}

void LoadTimingCommand::execute(const std::filesystem::path& assets,
                                const std::filesystem::path& report) {
    using Json = nlohmann::json;
    if (std::filesystem::exists(report)) {
        throw std::runtime_error("Figure report exists; choose a new path");
    }
    Json rows = Json::array();
    usize loaded = 0;
    for (const auto& sample : measure(assets)) {
        rows.push_back({{"character", sample.character},
                        {"color", sample.color},
                        {"level", sample.level},
                        {"loaded", sample.loaded},
                        {"load_ms", sample.milliseconds},
                        {"texture_count", sample.textures},
                        {"texture_bytes", sample.bytes}});
        loaded += sample.loaded ? 1 : 0;
    }
    writeTextFile(
        report,
        Json{{"schema", 1}, {"headless", true}, {"loaded", loaded}, {"samples", rows}}.dump(2));
    if (loaded == 0) {
        throw std::runtime_error("No requested costume could be opened");
    }
}
}
