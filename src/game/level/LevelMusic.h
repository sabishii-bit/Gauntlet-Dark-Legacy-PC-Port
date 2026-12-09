#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

#include "game/level/LevelCatalog.h"

namespace gdl::game {

/** A level's music as one stream, for a place that is not the level itself. */
struct LevelMusic {
    std::shared_ptr<StreamSource> track; ///< its first area's parts in turn, the last repeating
    f32 volume = 1.0f;                   ///< the level's own
};

/** Whether Dark Legacy's `level` ("G1") has music openLevelMusic would open: the catalogue
 * names it, its realm's records name a stream, and every part of its first area is among the
 * game's files under `unpackedRoot`. Nothing is opened or logged. */
bool levelMusicFound(const std::filesystem::path& unpackedRoot, const LevelCatalog& catalog,
                     std::string_view level);

/** The music Dark Legacy's `level` opens on, from the game's data under `unpackedRoot`, ready to
 * play from its start; none, with a warning only when a stream found will not open, where
 * levelMusicFound finds none. */
std::optional<LevelMusic> openLevelMusic(const std::filesystem::path& unpackedRoot,
                                         const LevelCatalog& catalog, std::string_view level);

} // namespace gdl::game
