#include <filesystem>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/audio/StreamSource.h"
#include "engine/platform/Paths.h"

#include "expansions/shared/app/LegendsSoundtracks.h"
#include "game/app/Gauntlet.h"
#include "game/audio/LevelSoundtracks.h"

namespace gdl::game {
namespace {
/** Where the soundtracks' music is looked for: from the game's own data, as the HUD looks' art
 * is. */
LegendsSoundtrackRoots soundtrackRoots(const std::filesystem::path& assetRoot) {
    std::error_code error;
    auto working = std::filesystem::current_path(error); // none when it cannot be read
    return {.assetRoot = assetRoot,
            .executableDirectory = paths::executableDirectory(),
            .workingDirectory = std::move(working)};
}
} // namespace

std::vector<SoundtrackOffer> Gauntlet::SoundtrackRouting::offers(std::string_view level) {
    return legendsSoundtracks(level, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

std::shared_ptr<StreamSource> Gauntlet::SoundtrackRouting::open(std::string_view id,
                                                                std::string_view level) {
    return openLegendsSoundtrack(id, level, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

std::vector<SoundtrackOffer> Gauntlet::SettingsRouting::soundtracks() {
    // The level in play, when it is one of Dark Legacy's own: a level an expansion brought has
    // its own music, and no soundtrack has a track for it.
    const bool playing = m_game.m_play->scene.isOpen();
    if (playing && m_game.m_play->world.imported() != nullptr) {
        auto offers = m_game.m_soundtracks.offers({});
        for (SoundtrackOffer& offer : offers) {
            offer.hasTrack = false;
        }
        return offers;
    }
    return m_game.m_soundtracks.offers(playing ? std::string_view{m_game.m_play->world.ref().name}
                                               : std::string_view{});
}

} // namespace gdl::game
