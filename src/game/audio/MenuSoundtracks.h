#pragma once

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/StreamSource.h"

#include "game/audio/LevelSoundtracks.h"

namespace gdl::game {

/** The soundtracks as the title and character selection ask them for main menu music, and
 * character selection for its own: main menu or character selection music that would not open is
 * not asked for again while the game runs, so neither an attract loop left running nor each
 * selection reads it again or warns again. The levels' asks pass through unchanged. */
class MenuSoundtracks final : public LevelSoundtracks {
public:
    explicit MenuSoundtracks(LevelSoundtracks& soundtracks) : m_soundtracks(soundtracks) {}

    std::vector<SoundtrackOffer> offers(std::string_view level) override;
    std::shared_ptr<StreamSource> open(std::string_view id, std::string_view level) override;
    /** As the soundtracks underneath offer them, each whose music would not open without its
     * track. */
    std::vector<SoundtrackOffer> titleOffers() override;
    /** As the soundtracks underneath open it, but null without asking them for music that
     * opened as nothing or threw before. A throw passes on. */
    std::shared_ptr<StreamSource> openTitle(std::string_view id) override;
    /** As the soundtracks underneath open it, but its own without a track, without asking them,
     * for selection music of its own that opened as nothing or threw before. A throw passes
     * on. */
    SelectionMusic openSelection(std::string_view id) override;

private:
    LevelSoundtracks& m_soundtracks;
    std::set<std::string, std::less<>> m_refused; ///< main menu music that would not open
    /** Character selection music of a soundtrack's own that would not open. */
    std::set<std::string, std::less<>> m_refusedSelection;
};

} // namespace gdl::game
