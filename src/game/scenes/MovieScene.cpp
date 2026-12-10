#include "game/scenes/MovieScene.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Types.h"

namespace gdl::game {

namespace {

constexpr f32 kMovieDepth = 0.5f;

} // namespace

bool MovieScene::open(RenderDevice& device, AudioMixer& mixer, const std::filesystem::path& file,
                      SoundClip sound) {
    return open(device, &mixer, file, std::move(sound));
}
bool MovieScene::open(RenderDevice& device, AudioMixer* mixer, const std::filesystem::path& file,
                      SoundClip sound) {
    close();
    if (!m_playback.open(file,
                         MovieSound{sound.sampleRate, sound.channels, std::move(sound.samples)})) {
        return false;
    }
    const MovieInfo& info = m_playback.info();
    m_texture = device.createTexture(TextureDesc{info.width, info.height, TextureFilter::Linear},
                                     m_playback.frame().pixels);
    m_mixer = mixer;
    m_textureDirty = false;
    return true;
}

void MovieScene::close() {
    if (m_audio) {
        m_audio->stop();
        m_audio.reset();
    }
    m_mixer = nullptr;
    m_texture.reset();
    m_playback.close();
    m_audioScratch.clear();
    m_textureDirty = false;
}

void MovieScene::setVolume(f32 volume) {
    m_volume = std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.0f) : 0.0f;
    if (m_audio) {
        m_audio->setVolume(m_volume);
    }
}

bool MovieScene::update(f64 deltaSeconds) {
    if (!isOpen()) {
        return false;
    }
    // The picture keeps to the sound as the mixer plays it.
    const bool playing = m_playback.update(
        deltaSeconds, m_audio ? std::optional{m_audio->playedSeconds()} : std::nullopt);
    if (m_playback.frameChanged()) {
        m_textureDirty = true;
    }

    const MovieInfo& info = m_playback.info();
    if (!m_audio && info.hasAudio && info.audioReady && m_mixer != nullptr) {
        m_audio = m_mixer->createStream(AudioStreamDesc{info.audioSampleRate, info.audioChannels});
        m_audio->setVolume(m_volume);
    }
    m_audioScratch.clear();
    m_playback.takeAudio(m_audioScratch);
    if (m_audio) {
        if (!m_audioScratch.empty()) {
            m_audio->push(m_audioScratch);
        }
        if (!playing) {
            m_audio->finish();
        }
    }
    return playing;
}

void MovieScene::render(RenderDevice& device, const Mat4& projection, const Rect& frame) {
    if (!m_texture) {
        return;
    }
    if (m_textureDirty) {
        device.updateTexture(*m_texture, m_playback.frame().pixels);
        m_textureDirty = false;
    }
    m_batch.clear();
    m_batch.rect(frame, kMovieDepth, Color::white());
    device.draw(m_batch, *m_texture, projection);
}

bool MovieQueue::update(MovieScene& scene, f64 deltaSeconds, const Start& start) {
    while (!m_movies.empty()) {
        if (m_playing) {
            if (scene.update(deltaSeconds)) {
                return true;
            }
            scene.close();
            m_playing = false;
            m_movies.pop_front();
        } else if (start(m_movies.front())) {
            // Its first frame is shown before its clock moves.
            m_playing = true;
            return true;
        } else {
            m_movies.pop_front();
        }
    }
    return false;
}

} // namespace gdl::game
