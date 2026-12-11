#include "game/audio/MenuMusic.h"

#include <algorithm>
#include <exception>
#include <utility>

#include "game/config/GameConfig.h"

namespace gdl::game {

namespace {
/** The volume of the voice heard: each track is at its own loudness already. */
constexpr f32 kHeardVolume = 1.0f;
constexpr f32 kUnheardVolume = 0.0f;

/** The volume soundtrack `id` starts at while `asked` is the one asked to be heard. */
f32 volumeOf(std::string_view id, std::string_view asked) {
    return id == asked ? kHeardVolume : kUnheardVolume;
}
} // namespace

void MenuMusic::prepare(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
                        std::string_view heard) {
    stop(&player);
    m_asked = heard;
    for (Track& track : others) {
        if (track.stream != nullptr) {
            m_waiting.push_back(
                {.id = std::move(track.id),
                 .stream = std::make_shared<ReadAheadStream>(std::move(track.stream))});
        }
    }
    if (own != nullptr) {
        const SoundHandle handle =
            player.play(*own, volumeOf(kDarkLegacySoundtrack, m_asked), SoundCategory::Music);
        if (handle != kNoSound) {
            m_voices.push_back({.id = std::string(kDarkLegacySoundtrack), .handle = handle});
        }
    }
    settle(player);
    readAhead(player);
}

void MenuMusic::join(SoundPlayer& player) {
    std::vector<Waiting> waiting = std::exchange(m_waiting, {});
    // All in the one call, so that they begin together at the mixer. Each is kept as it starts,
    // so a throw leaves none both playing and waiting.
    try {
        for (Waiting& track : waiting) {
            const SoundHandle handle = player.playStream(
                track.stream, true, volumeOf(track.id, m_asked), SoundCategory::Music);
            if (handle != kNoSound) {
                m_voices.push_back({.id = std::move(track.id),
                                    .handle = handle,
                                    .stream = std::move(track.stream)});
            }
        }
    } catch (...) {
        settle(player);
        throw;
    }
    settle(player);
}

void MenuMusic::part(SoundPlayer& player) {
    std::vector<Voice> kept;
    for (Voice& voice : m_voices) {
        if (voice.stream == nullptr) {
            kept.push_back(std::move(voice));
            continue;
        }
        // A stopped voice is never read again, so its stream can start over at once.
        player.stop(voice.handle);
        voice.stream->rewind();
        m_waiting.push_back({.id = std::move(voice.id), .stream = std::move(voice.stream)});
    }
    m_voices = std::move(kept);
    settle(player);
    readAhead(player);
}

void MenuMusic::start(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
                      std::string_view heard) {
    prepare(player, own, std::move(others), heard);
    join(player);
}

void MenuMusic::choose(SoundPlayer& player, std::string_view id) {
    if (m_voices.empty() && m_waiting.empty()) {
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
    // One asked for that waits is silence until it joins, never Dark Legacy's in its place.
    const bool waits =
        std::ranges::any_of(m_waiting, [&](const Waiting& track) { return track.id == m_asked; });
    auto heard = m_voices.end();
    if (!waits) {
        heard = playingAs(m_asked);
        if (heard == m_voices.end()) {
            heard = playingAs(kDarkLegacySoundtrack);
        }
    }
    m_heard = heard != m_voices.end() ? static_cast<usize>(heard - m_voices.begin()) : kNone;
    for (usize i = 0; i < m_voices.size(); ++i) {
        player.setVolume(m_voices[i].handle, i == m_heard ? kHeardVolume : kUnheardVolume);
    }
}

void MenuMusic::readAhead(SoundPlayer& player) {
    // Decoded now, so that the press that joins them decodes nothing. One that throws goes, the
    // rest are still decoded, and the first throw is passed on.
    std::exception_ptr failure;
    std::vector<Waiting> kept;
    for (Waiting& track : m_waiting) {
        try {
            track.stream->readAhead(SoundPlayer::kLookaheadSeconds);
            kept.push_back(std::move(track));
        } catch (...) {
            if (failure == nullptr) {
                failure = std::current_exception();
            }
        }
    }
    m_waiting = std::move(kept);
    if (failure != nullptr) {
        settle(player);
        std::rethrow_exception(failure);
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
    m_waiting.clear();
    m_heard = kNone;
    m_asked.clear();
}

} // namespace gdl::game
