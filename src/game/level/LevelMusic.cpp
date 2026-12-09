#include "game/level/LevelMusic.h"

#include <algorithm>
#include <exception>
#include <format>
#include <utility>
#include <vector>

#include "engine/assets/WorldData.h"
#include "engine/audio/AdsStream.h"
#include "engine/audio/StreamPlaylist.h"
#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"

#include "game/audio/LevelStreams.h"

namespace gdl::game {
namespace {

/** A level's music as its records name it: the files of its first area's parts, in order. */
struct LevelStreams {
    std::vector<std::filesystem::path> parts;
    f32 volume = 1.0f;
};

/** The first area's stream files of `level`; none when the level, its stream or a part of it
 * is not found. */
std::optional<LevelStreams> streamsOf(const std::filesystem::path& unpackedRoot,
                                      const LevelCatalog& catalog, std::string_view level) {
    const std::optional<LevelRef> ref = catalog.byName(level);
    if (!ref) {
        return std::nullopt;
    }
    const AssetLocator assets{unpackedRoot};
    const auto file = assets.find(ref->worldDataFile());
    WorldData realm;
    if (!file || !realm.load(*file)) {
        return std::nullopt;
    }
    const LevelInfo* info = realm.level(ref->name);
    const LevelAudioInfo* audio = info != nullptr ? realm.audio(info->audioIndex) : nullptr;
    if (audio == nullptr || audio->stream.empty()) {
        return std::nullopt;
    }
    LevelStreams streams{.parts = {}, .volume = info->musicVolume};
    const s32 parts = std::max(audio->parts.front(), 1);
    for (s32 part = 0; part < parts; ++part) {
        const auto stream = assets.find(std::format(
            "STREAMS/{}.ads", levelStreamName(audio->stream, audio->areas, parts, 0, part)));
        if (!stream) {
            return std::nullopt;
        }
        streams.parts.push_back(*stream);
    }
    return streams;
}

} // namespace

bool levelMusicFound(const std::filesystem::path& unpackedRoot, const LevelCatalog& catalog,
                     std::string_view level) {
    return streamsOf(unpackedRoot, catalog, level).has_value();
}

std::optional<LevelMusic> openLevelMusic(const std::filesystem::path& unpackedRoot,
                                         const LevelCatalog& catalog, std::string_view level) {
    const std::optional<LevelStreams> streams = streamsOf(unpackedRoot, catalog, level);
    if (!streams) {
        return std::nullopt;
    }
    try {
        std::vector<std::unique_ptr<StreamSource>> parts;
        for (const std::filesystem::path& file : streams->parts) {
            auto part = std::make_unique<AdsStream>();
            if (!part->open(file)) {
                log::warn("Level music: {}'s stream would not open", level);
                return std::nullopt;
            }
            parts.push_back(std::move(part));
        }
        return LevelMusic{.track = std::make_shared<StreamPlaylist>(std::move(parts)),
                          .volume = streams->volume};
    } catch (const std::exception& error) {
        log::warn("Level music: {}'s stream: {}", level, error.what());
        return std::nullopt;
    }
}

} // namespace gdl::game
