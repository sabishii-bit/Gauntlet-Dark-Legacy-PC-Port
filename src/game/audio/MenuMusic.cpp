#include "game/audio/MenuMusic.h"

#include <algorithm>
#include <utility>

#include "game/config/GameConfig.h"

namespace gdl::game {

namespace {
/** The volume of the voice heard: each track is at its own loudness already. */
constexpr f32 kHeardVolume = 1.0f;
constexpr f32 kUnheardVolume = 0.0f;
} // namespace

void MenuMusic::start(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
                      std::string_view heard) {
    stop(&player);
    m_asked = heard;
    const auto volumeOf = [&](std::string_view id) {
        return id == heard ? kHeardVolume : kUnheardVolume;
    };
    // All in the one call, so that they begin together at the mixer.
    if (own != nullptr) {
        const SoundHandle handle =
            player.play(*own, volumeOf(kDarkLegacySoundtrack), SoundCategory::Music);
        if (handle != kNoSound) {
            m_voices.push_back({.id = std::string(kDarkLegacySoundtrack), .handle = handle});
        }
    }
    for (Track& track : others) {
        const SoundHandle handle = player.playStream(std::move(track.stream), true,
                                                     volumeOf(track.id), SoundCategory::Music);
        if (handle != kNoSound) {
            m_voices.push_back({.id = std::move(track.id), .handle = handle});
        }
    }
    settle(player);
}

void MenuMusic::choose(SoundPlayer& player, std::string_view id) {
    if (m_voices.empty()) {
        return;
    }
    if (id == m_asked && (m_heard == kNone || player.isPlaying(m_voices[m_heard].handle))) {
        return;
    }
    m_asked = id;
    settle(player);
}

void MenuMusic::settle(SoundPlayer& player) {
    const auto playingAs = [&](std::string_view id) {
        return std::ranges::find_if(m_voices, [&](const Voice& voice) {
            return voice.id == id && player.isPlaying(voice.handle);
        });
    };
    auto heard = playingAs(m_asked);
    if (heard == m_voices.end()) {
        heard = playingAs(kDarkLegacySoundtrack);
    }
    m_heard = heard != m_voices.end() ? static_cast<usize>(heard - m_voices.begin()) : kNone;
    for (usize i = 0; i < m_voices.size(); ++i) {
        player.setVolume(m_voices[i].handle, i == m_heard ? kHeardVolume : kUnheardVolume);
    }
}

std::string_view MenuMusic::heard() const {
    return m_heard != kNone ? std::string_view{m_voices[m_heard].id} : std::string_view{};
}

SoundHandle MenuMusic::heardHandle() const {
    return m_heard != kNone ? m_voices[m_heard].handle : kNoSound;
}

SoundHandle MenuMusic::handOver(SoundPlayer& player) {
    const SoundHandle kept = heardHandle();
    for (const Voice& voice : m_voices) {
        if (voice.handle != kept) {
            player.stop(voice.handle);
        }
    }
    forget();
    return kept;
}

void MenuMusic::stop(SoundPlayer* player) {
    if (player != nullptr) {
        for (const Voice& voice : m_voices) {
            player->stop(voice.handle);
        }
    }
    forget();
}

void MenuMusic::forget() {
    m_voices.clear();
    m_heard = kNone;
    m_asked.clear();
}

} // namespace gdl::game
