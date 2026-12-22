#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <memory>
#include <utility>

#include "engine/audio/AdsStream.h"
#include "engine/audio/StreamPlaylist.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/audio/LevelStreams.h"

namespace gdl::game {
void LevelSoundscape::updateMusicAreas(std::span<const Vec3> listeners, const WorldScene* world) {
    if (const std::optional<MusicCue> cue = m_areas.update(listeners, m_sim.music.area, world);
        cue.has_value()) {
        selectMusicArea(cue->area, cue->how);
    }
}

s32 LevelSoundscape::partsOf(s32 area) const {
    if (area < 0 || static_cast<usize>(area) >= m_streamParts.size()) {
        return 1;
    }
    return std::max(m_streamParts[static_cast<usize>(area)], 1);
}

std::string LevelSoundscape::streamName(s32 area, s32 part) const {
    return levelStreamName(m_stream, m_streamAreas, partsOf(area), area, part);
}

std::vector<std::unique_ptr<StreamSource>> LevelSoundscape::openArea(s32 area) const {
    std::vector<std::unique_ptr<StreamSource>> parts;
    if (m_assets == nullptr) {
        return parts;
    }
    for (s32 i = 0; i < partsOf(area); ++i) {
        const std::string name = streamName(area, i);
        const auto file = m_assets->find(std::format("STREAMS/{}.ads", name));
        if (!file.has_value()) {
            log::warn("Level music stream {} is not among the game's files", name);
            return {};
        }
        auto part = std::make_unique<AdsStream>();
        if (!part->open(*file)) {
            return {};
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

void LevelSoundscape::startMusic(const AssetLocator* assets, f32 volume) {
    requirePresentation("starting a music stream during a native tick");

    m_sim.cuesEnabled = true;
    if (assets == nullptr || m_stream.empty()) {
        return;
    }

    m_assets = assets;
    m_musicVolume = volume;
    m_sim.music.area = 0;
    m_sim.music.how = MusicSwitch::AtPartEnd;
    m_sim.music.enabled = true;
    m_sim.duck = 0;
    m_sim.duckScale = 1;
    m_sim.music.start = ++m_sim.music.revision;
    applyMusicRequest();
}

void LevelSoundscape::offerSoundtracks(std::vector<Soundtrack> tracks) {
    requirePresentation("offering soundtracks during a native tick");
    stopTracks();
    m_tracks.clear();
    for (Soundtrack& offered : tracks) {
        if (offered.track != nullptr) {
            m_tracks.push_back({.id = std::move(offered.id), .source = std::move(offered.track)});
        }
    }
    if (m_musicOn) {
        startTracks();
    }
}

void LevelSoundscape::chooseSoundtrack(std::string_view id) {
    requirePresentation("choosing a soundtrack during a native tick");
    m_chosen = id;
    applyMusicVolume();
}

void LevelSoundscape::holdMusic(bool held) {
    requirePresentation("holding the music during a native tick");
    m_musicHeld = held;
    applyMusicVolume();
}

std::string_view LevelSoundscape::soundtrackHeard() const {
    const Track* heard = heardTrack();
    return heard != nullptr ? std::string_view{heard->id} : std::string_view{};
}

const LevelSoundscape::Track* LevelSoundscape::heardTrack() const {
    if (m_output == nullptr) {
        return nullptr;
    }
    for (const Track& track : m_tracks) {

        if (track.id == m_chosen && m_output->isPlaying(track.voice)) {
            return &track;
        }
    }
    return nullptr;
}

void LevelSoundscape::startTracks() {
    if (m_output == nullptr) {
        return;
    }
    for (Track& track : m_tracks) {
        stop(track.voice);
        if (track.played) {
            track.source->rewind();
        }
        track.played = true;
        track.voice = m_output->playStream(track.source, true, 0.0f, SoundCategory::Music);
    }
    applyMusicVolume();
}

void LevelSoundscape::stopTracks() {
    for (Track& track : m_tracks) {
        stop(track.voice);
        track.voice = kNoSound;
    }
}

void LevelSoundscape::selectMusicArea(s32 area, MusicSwitch how) {
    m_sim.music.area = area;
    m_sim.music.how = how;
    ++m_sim.music.revision;
}

void LevelSoundscape::applyMusicRequest() {
    const MusicRequest& requested = m_sim.music;
    if (m_musicPlayback.applied == requested) {
        return;
    }
    const bool restart =
        requested.start != m_musicPlayback.applied.start || !m_musicPlayback.applied.enabled;
    m_musicPlayback.applied = requested;
    m_musicPlayback.area = requested.area;
    m_musicPlayback.how = requested.how;
    if (!requested.enabled) {
        stopMusic();
        stopTracks();
        m_musicOn = false;
        m_musicSilent = false;
        m_playingArea = -1;
        return;
    }
    m_musicOn = true;
    if (restart) {
        m_musicPlayback.level = kFullLevel;
        m_musicPlayback.trackLevel = kFullLevel;
        m_musicPlayback.frames = 0;
        m_musicPlayback.ambientDuck = 0;
        if (m_output != nullptr && m_assets != nullptr) {
            playArea(std::clamp(requested.area, 0, m_streamAreas - 1));

            startTracks();
        }
    }
}

void LevelSoundscape::followMusic(const AssetLocator* assets, s32 area, s32 level, f32 volume) {
    requirePresentation("following mixer music during a native tick");
    if (m_output == nullptr || assets == nullptr || area < -1 || area >= m_streamAreas ||
        level < 0 || level > kFullLevel) {
        return;
    }
    m_assets = assets;
    m_musicVolume = volume;
    m_musicPlayback.level = level;
    m_musicPlayback.trackLevel = level;
    if (area == -1) {
        stopMusic();
        stopTracks();
        m_playingArea = -1;
        return;
    }
    if (area != m_playingArea) {
        playArea(area);
    }
    applyMusicVolume();
}

void LevelSoundscape::bossAwake(bool awake) {
    if (awake && !m_sim.bossAwake) {
        selectMusicArea(1, MusicSwitch::Faded);
    }
    m_sim.bossAwake = awake;
}

void LevelSoundscape::duckMusic(f32 seconds, f32 scale) {

    constexpr f32 kLeastScale = 0.2f;
    m_sim.duck = std::max(seconds, 0.0f);
    m_sim.duckScale = scale < kLeastScale ? kLeastScale : std::min(scale, 1.0f);
}

void LevelSoundscape::duckAmbientMusic(f32 seconds, f32 scale) {
    requirePresentation("ducking ambient music during native capture");
    if (!std::isfinite(seconds) || !std::isfinite(scale)) {
        return;
    }
    m_musicPlayback.ambientDuck = std::max(seconds, 0.0f);
    m_musicPlayback.ambientDuckScale = std::clamp(scale, 0.2f, 1.0f);
}

void LevelSoundscape::updateMusic(f32 seconds) {

    if (m_streamAreas <= 1 && m_sim.music.area != 0) {
        m_sim.music.area = 0;
        m_sim.music.how = MusicSwitch::AtPartEnd;
    }
    m_sim.duck = std::max(m_sim.duck - seconds, 0.0f);
    if (recording()) {
        return;
    }
    serviceMusic(seconds);
}

void LevelSoundscape::serviceMusic(f32 seconds) {
    applyMusicRequest();
    if (m_output == nullptr || m_assets == nullptr || !m_musicOn) {
        return;
    }
    m_musicPlayback.ambientDuck = std::max(m_musicPlayback.ambientDuck - seconds, 0.0f);
    m_musicPlayback.frames += seconds * kMusicRate;
    while (m_musicPlayback.frames >= 1.0f) {
        m_musicPlayback.frames -= 1.0f;
        stepMusic();
    }
}

void LevelSoundscape::stepMusic() {
    setupStreams();
    s32 ducked = kFullLevel;
    if (m_sim.duck > 0.0f || m_musicPlayback.ambientDuck > 0.0f) {
        const auto scale = m_sim.duck > 0 ? m_sim.duckScale : m_musicPlayback.ambientDuckScale;
        ducked = static_cast<s32>(static_cast<f32>(kFullLevel) * scale);
    }
    s32 target = ducked;
    if (m_musicPlayback.how == MusicSwitch::Faded && m_musicPlayback.area != m_playingArea &&
        m_streamAreas > 1) {
        target = m_musicPlayback.level > kFadedLevel ? m_musicPlayback.level - kFadeStep
                                                     : m_musicPlayback.level;
    }
    const s32 step = std::clamp(target - m_musicPlayback.level, -kRiseStep, kRiseStep);
    const s32 trackStep = std::clamp(ducked - m_musicPlayback.trackLevel, -kRiseStep, kRiseStep);
    if (step == 0 && trackStep == 0) {
        return;
    }
    m_musicPlayback.level += step;
    m_musicPlayback.trackLevel += trackStep;
    applyMusicVolume();
}

void LevelSoundscape::setupStreams() {
    if (m_playlist != nullptr && m_playlist->followed() != m_followsTaken) {

        m_followsTaken = m_playlist->followed();
        m_playingArea = m_followArea;
        m_followArea = -1;
    }
    const s32 area = std::clamp(m_musicPlayback.area, 0, m_streamAreas - 1);
    if (m_music != kNoSound) {
        if (m_musicPlayback.area == m_playingArea) {
            if (m_followArea >= 0) {
                m_playlist->follow({});
                m_followArea = -1;
            }
            return;
        }
        if (m_musicPlayback.how == MusicSwitch::AtPartEnd) {

            if (m_streamAreas > 1 && m_playlist != nullptr && m_followArea != area) {
                m_followArea = area;
                if (auto parts = openArea(area); !parts.empty()) {
                    try {
                        m_playlist->follow(std::move(parts));
                    } catch (const std::exception& e) {
                        log::warn("Level music {}: {}", streamName(area, 0), e.what());
                    }
                }
            }
            return;
        }
        if (m_musicPlayback.how == MusicSwitch::Faded && m_musicPlayback.level > kFadedLevel) {
            return;
        }
        if (m_streamAreas <= 1) {
            m_musicPlayback.area = 0;
            m_musicPlayback.how = MusicSwitch::AtPartEnd;
            return;
        }
    } else if (m_musicSilent && m_musicPlayback.area == m_playingArea) {
        return;
    }
    playArea(area);
}

void LevelSoundscape::playArea(s32 area) {
    std::vector<std::unique_ptr<StreamSource>> parts = openArea(area);
    stopMusic();
    m_playingArea = area;

    m_musicPlayback.how = MusicSwitch::AtPartEnd;
    m_musicSilent = parts.empty();
    if (parts.empty()) {
        return;
    }
    try {
        m_playlist = std::make_shared<StreamPlaylist>(std::move(parts));
    } catch (const std::exception& e) {
        log::warn("Level music {}: {}", streamName(area, 0), e.what());
        m_musicSilent = true;
        return;
    }
    m_music = m_output->playStream(m_playlist, false, musicVolume(), SoundCategory::Music);
}

f32 LevelSoundscape::musicVolume() const {
    if (m_musicHeld || heardTrack() != nullptr) {
        return 0.0f;
    }
    return static_cast<f32>(m_musicPlayback.level) / static_cast<f32>(kFullLevel) * m_musicVolume;
}

f32 LevelSoundscape::trackVolume(const Track& track) const {

    return !m_musicHeld && &track == heardTrack()
               ? static_cast<f32>(m_musicPlayback.trackLevel) / static_cast<f32>(kFullLevel)
               : 0.0f;
}

void LevelSoundscape::applyMusicVolume() {
    if (m_output == nullptr) {
        return;
    }
    if (m_music != kNoSound) {
        m_output->setVolume(m_music, musicVolume());
    }
    for (const Track& track : m_tracks) {
        if (track.voice != kNoSound) {
            m_output->setVolume(track.voice, trackVolume(track));
        }
    }
}

void LevelSoundscape::stopMusic() {
    stop(m_music);
    m_music = kNoSound;
    m_playlist.reset();
    m_followArea = -1;
    m_followsTaken = 0;
}

}
