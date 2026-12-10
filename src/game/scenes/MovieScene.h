#pragma once

#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/AudioStream.h"
#include "engine/audio/SoundClip.h"
#include "engine/codec/MoviePlayback.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/ImmediateBatch.h"
#include "engine/render/RenderDevice.h"
#include "engine/render/RenderTypes.h"

namespace gdl::game {

/** A movie whose sound is kept apart from its picture, to play from the picture's start. */
struct MovieSource {
    std::filesystem::path picture;
    SoundClip sound;
};

/** Plays one full-motion-video file across the whole frame with its audio track. */
class MovieScene {
public:
    /** Opens the movie and creates its GPU and audio resources; false if it cannot be played.
     * `sound` is the sound of a movie whose file holds the picture alone. */
    bool open(RenderDevice& device, AudioMixer& mixer, const std::filesystem::path& file,
              SoundClip sound = {});
    /** Optional audio output for headless presentation tests or a disabled sound device. */
    bool open(RenderDevice& device, AudioMixer* mixer, const std::filesystem::path& file,
              SoundClip sound = {});
    void close();
    bool isOpen() const { return m_playback.isOpen(); }
    /** Movie gain, independent of music/effects; retained across movie changes. */
    void setVolume(f32 volume);

    /** Advances playback; returns false when the movie has finished. */
    bool update(f64 deltaSeconds);

    /** Draws the current frame stretched over `frame`. Must be the frame's first draw. */
    void render(RenderDevice& device, const Mat4& projection, const Rect& frame);

private:
    MoviePlayback m_playback;
    std::unique_ptr<Texture> m_texture;
    AudioMixer* m_mixer = nullptr;
    std::shared_ptr<AudioStream> m_audio;
    std::vector<f32> m_audioScratch;
    ImmediateBatch m_batch;
    bool m_textureDirty = false;
    f32 m_volume = 1.0f;
};

/** Movies played one after another, each to its end. */
class MovieQueue {
public:
    /** Opens a movie on the scene the queue is updated with; false when it cannot be played. */
    using Start = std::function<bool(const MovieSource&)>;

    void add(MovieSource movie) { m_movies.push_back(std::move(movie)); }
    bool empty() const { return m_movies.empty(); }
    usize size() const { return m_movies.size(); }

    /** Advances the movie on `scene`, opening the next with `start` as each ends; false once
     * the last has ended, the queue then empty. A movie `start` cannot open is passed over. */
    bool update(MovieScene& scene, f64 deltaSeconds, const Start& start);

private:
    std::deque<MovieSource> m_movies;
    bool m_playing = false; ///< the first of them is on the scene
};

} // namespace gdl::game
