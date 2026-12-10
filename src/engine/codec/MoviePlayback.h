#pragma once

#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "engine/codec/AdsAudio.h"
#include "engine/codec/AviReader.h"
#include "engine/codec/Mpeg1Video.h"
#include "engine/codec/VqVideoDecoder.h"
#include "engine/core/Types.h"
#include "engine/render/Image.h"

namespace gdl {

struct MovieInfo {
    u32 width = 0;
    u32 height = 0;
    f64 framesPerSecond = 0.0;
    u32 frameCount = 0;
    bool hasAudio = false;
    bool audioReady = false; ///< sample rate and channel count are final
    u32 audioSampleRate = 0;
    u32 audioChannels = 0;
};

/** A movie's sound kept apart from its picture: interleaved samples in [-1, 1]. */
struct MovieSound {
    u32 sampleRate = 0;
    u32 channels = 0;
    std::vector<f32> samples;

    usize frames() const { return channels == 0 ? 0 : samples.size() / channels; }
};

/**
 * Drives a movie in real time without touching the GPU or the sound card: reads the file,
 * decodes the frames that are due, and hands out audio samples as they arrive. A movie is an
 * AVI of VQ video with its sound inside, or an MPEG-1 video stream with its sound kept apart.
 */
class MoviePlayback {
public:
    /** Opens a movie file; logs and returns false when it cannot be played. `sound` is the
     * whole sound of a movie that carries none itself, played once from the picture's start
     * however long either lasts; a movie with its own sound ignores it. */
    bool open(const std::filesystem::path& path, MovieSound sound = {});
    void close();
    bool isOpen() const { return m_reader != nullptr || m_mpeg != nullptr; }

    const MovieInfo& info() const { return m_info; }

    /** Advances the movie; returns false once it is over. The first call starts its clock
     * without advancing it, as the original's first update primes the sound and no more, so
     * the time a level took to load never puts the picture ahead. `audioSeconds`, when given,
     * is how much of the movie's sound the mixer has played: while that advances the picture
     * keeps to it; when it does not (no sound device, the sound finished) the picture runs on
     * `deltaSeconds`, up to a quarter second a call. */
    bool update(f64 deltaSeconds, std::optional<f64> audioSeconds = std::nullopt);

    /** True when the last update() decoded at least one new frame. */
    bool frameChanged() const { return m_frameChanged; }
    const Image& frame() const;
    u32 decodedFrames() const { return m_decodedFrames; }
    f64 playTime() const { return m_playTime; }

    /** Appends the interleaved float samples decoded since the last call and forgets them. */
    void takeAudio(std::vector<f32>& out);

private:
    enum class AudioCoding : u8 { Unknown, Pcm, Ads };

    void openAvi(const std::filesystem::path& path);
    void openMpeg(const std::filesystem::path& path, MovieSound sound);
    bool decodeFrame();
    void fillLookahead();
    void queueSound();
    bool demuxNext();
    void queueAudio(std::span<const u8> data);
    void queuePcm(std::span<const u8> data);
    void queueAds(std::span<const u8> data);
    void countQueuedAudio(usize samplesBefore);

    std::unique_ptr<AviReader> m_reader;
    std::unique_ptr<VqVideoDecoder> m_decoder;
    std::unique_ptr<Mpeg1VideoDecoder> m_mpeg;
    MovieSound m_sound;  ///< the sound kept apart from an MPEG-1 picture
    usize m_soundAt = 0; ///< how many of its samples have been handed out
    MovieInfo m_info;
    AviAudioFormat m_audioFormat;
    AudioCoding m_audioCoding = AudioCoding::Unknown;
    AdsAudioDecoder m_ads;
    std::vector<u8> m_adsHeaderBytes;
    u32 m_videoStream = 0;
    u32 m_audioStream = 0;
    std::deque<std::vector<u8>> m_pendingVideo;
    std::vector<f32> m_audio;
    f64 m_audioQueuedSeconds = 0.0;
    f64 m_playTime = 0.0;
    f64 m_audioClock = 0.0; ///< the sound's clock as last followed
    u32 m_decodedFrames = 0;
    bool m_primed = false; ///< the first update has started the clock
    bool m_frameChanged = false;
    bool m_endOfStream = false;
    bool m_reportedDecodeError = false;
};

} // namespace gdl
