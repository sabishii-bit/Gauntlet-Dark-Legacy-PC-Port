#include "expansions/shared/app/LegendsWorldMusic.h"

#include <algorithm>
#include <utility>

namespace gdl::game {

bool LegendsWorldMusic::start(SoundPlayer& player, std::vector<Track> tracks) {
    clear();
    for (Track& track : tracks) {
        const bool own = m_voices.empty();
        // Each is unheard as it starts but the world's own.
        const SoundHandle handle =
            player.playStream(std::move(track.stream), true, own ? track.volume : 0.0f);
        if (handle == kNoSound) {
            if (own) {
                return false;
            }
            continue;
        }
        m_voices.push_back({.id = std::move(track.id), .handle = handle, .volume = track.volume});
    }
    m_asked = m_voices.empty() ? std::string{} : m_voices.front().id;
    return playing();
}

void LegendsWorldMusic::clear() {
    m_voices.clear();
    m_heard = 0;
    m_asked.clear();
}

std::string_view LegendsWorldMusic::game() const {
    return m_voices.empty() ? std::string_view{} : std::string_view{m_voices.front().id};
}

void LegendsWorldMusic::choose(SoundPlayer& player, std::string_view id) {
    if (m_voices.empty() || id == m_asked) {
        return;
    }
    m_asked = id;
    const auto chosen = std::ranges::find_if(m_voices, [&](const Voice& voice) {
        return voice.id == id && player.isPlaying(voice.handle);
    });
    m_heard = chosen != m_voices.end() ? static_cast<usize>(chosen - m_voices.begin()) : 0;
    for (usize i = 0; i < m_voices.size(); ++i) {
        player.setVolume(m_voices[i].handle, i == m_heard ? m_voices[i].volume : 0.0f);
    }
}

std::string_view LegendsWorldMusic::heard() const {
    return m_voices.empty() ? std::string_view{} : std::string_view{m_voices[m_heard].id};
}

} // namespace gdl::game
