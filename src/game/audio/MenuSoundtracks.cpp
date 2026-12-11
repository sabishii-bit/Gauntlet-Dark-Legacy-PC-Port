#include "game/audio/MenuSoundtracks.h"

namespace gdl::game {

std::vector<SoundtrackOffer> MenuSoundtracks::offers(std::string_view level) {
    return m_soundtracks.offers(level);
}

std::shared_ptr<StreamSource> MenuSoundtracks::open(std::string_view id, std::string_view level) {
    return m_soundtracks.open(id, level);
}

std::vector<SoundtrackOffer> MenuSoundtracks::titleOffers() {
    std::vector<SoundtrackOffer> offers = m_soundtracks.titleOffers();
    for (SoundtrackOffer& offer : offers) {
        if (m_refused.contains(offer.id)) {
            offer.hasTrack = false;
        }
    }
    return offers;
}

std::shared_ptr<StreamSource> MenuSoundtracks::openTitle(std::string_view id) {
    if (m_refused.contains(id)) {
        return nullptr; // its opener said why the first time
    }
    std::shared_ptr<StreamSource> track;
    try {
        track = m_soundtracks.openTitle(id);
    } catch (...) {
        m_refused.emplace(id);
        throw;
    }
    if (track == nullptr) {
        m_refused.emplace(id);
    }
    return track;
}

SelectionMusic MenuSoundtracks::openSelection(std::string_view id) {
    if (m_refusedSelection.contains(id)) {
        return {.own = true}; // its opener said why the first time
    }
    SelectionMusic music;
    try {
        music = m_soundtracks.openSelection(id);
    } catch (...) {
        m_refusedSelection.emplace(id);
        throw;
    }
    if (music.own && music.track == nullptr) {
        m_refusedSelection.emplace(id);
    }
    return music;
}

} // namespace gdl::game
