#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/AudioStream.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl {

using SoundHandle = u32;
inline constexpr SoundHandle kNoSound = 0;

/** Mixing groups with their own volume setting. */
enum class SoundCategory : u8 { Effects, Music, Movie, Count };

/**
 * Plays sound sequences through the mixer, feeding each voice's stream clip by clip so that
 * looping music keeps going and one-shot effects end on their own, and plays stream sources
 * (music decoded from disk as it goes) the same way.
 */
class SoundPlayer {
public:
    struct Event {
        enum class Kind : u8 { Play, Stop, Volume, Pan };
        Kind kind = Kind::Play;
        SoundHandle handle = kNoSound;
        SoundHandle after = kNoSound;
        std::string bank;
        u32 call = 0;
        f32 value = 1;
        SoundCategory category = SoundCategory::Effects;
    };
    using Observer = std::function<void(const Event&)>;
    /** Observe only the simulation calls inside this scope, not local menu cues,
     * mixer gains or streamed music. The observer must not mutate this player. */
    class Capture {
    public:
        Capture(SoundPlayer* player, Observer observer);
        ~Capture();
        Capture(const Capture&) = delete;
        Capture& operator=(const Capture&) = delete;

    private:
        SoundPlayer* m_player;
        Observer m_previous;
    };
    static constexpr f64 kLookaheadSeconds = 1.5;

    explicit SoundPlayer(AudioMixer& mixer);

    /** Starts a sequence; returns kNoSound when it has nothing to play. */
    SoundHandle play(const SoundSequence& sequence, f32 volume = 1.0f,
                     SoundCategory category = SoundCategory::Effects);

    /** Starts `sequence` once `previous` has ended (at once when it is not playing) and
     * returns the handle it plays under, which reports playing while it waits. */
    SoundHandle playAfter(SoundHandle previous, const SoundSequence& sequence, f32 volume = 1.0f,
                          SoundCategory category = SoundCategory::Effects);
    /** Plays a source, decoding it a piece ahead of the mixer; a looping one starts over
     * whenever it runs out. Null or an unplayable source gives kNoSound. */
    SoundHandle playStream(std::shared_ptr<StreamSource> source, bool loop, f32 volume = 1.0f,
                           SoundCategory category = SoundCategory::Music);

    /** Controls in [0, 1]. Bank sequences use their DCS command-level curve;
     * other sequences and streams use linear gain. Master remains a linear trim. */
    void setMasterVolume(f32 volume);
    void setCategoryVolume(SoundCategory category, f32 volume);
    /** A scale over a category's volume for what the game does to it for a while (the
     * music ducked under a menu), leaving the volume the player set alone. */
    void setCategoryScale(SoundCategory category, f32 scale);
    f32 masterVolume() const { return m_masterVolume; }
    f32 categoryVolume(SoundCategory category) const;
    f32 categoryScale(SoundCategory category) const;

    /** Changes a voice's own volume (0..1) or pan (-1..1), a chained one's before it starts
     * too; unknown handles are ignored. */
    void setVolume(SoundHandle handle, f32 volume);
    void setPan(SoundHandle handle, f32 pan);
    /** Holds every voice of a category where it is, still playing but silent, until let
     * go; a sequence waiting on one of them waits too. */
    void setCategoryPaused(SoundCategory category, bool paused);
    /** Fades a voice (or every voice) out over a few milliseconds; it no longer plays. */
    void stop(SoundHandle handle);
    void cancelQueued(SoundHandle handle);
    void stopAll();
    bool isPlaying(SoundHandle handle) const;
    usize voiceCount() const { return m_voices.size(); }

    /** Feeds voices that are running low and drops finished ones; call once per frame. */
    void update();

private:
    struct Voice {
        SoundHandle handle = kNoSound;
        std::shared_ptr<AudioStream> stream;
        std::shared_ptr<StreamSource> source; ///< set for a stream voice
        bool loop = false;
        SoundSequence sequence;
        SoundCategory category = SoundCategory::Effects;
        f32 volume = 1.0f;
        f32 pan = 0;
        usize nextStep = 0;
        bool finished = false; ///< fed to the end
        bool stopped = false;  ///< cut short: fading out, no longer playing
    };

    /** A sequence waiting for another voice to end. */
    struct Pending {
        SoundHandle handle = kNoSound;
        SoundHandle after = kNoSound;
        SoundSequence sequence;
        f32 volume = 1.0f;
        f32 pan = 0;
        SoundCategory category = SoundCategory::Effects;
    };

    SoundHandle start(const SoundSequence& sequence, f32 volume, SoundCategory category,
                      SoundHandle handle, f32 pan = 0);

    void applyVolume(Voice& voice) const;

    void feed(Voice& voice);
    void feedSource(Voice& voice);
    static void pushClip(AudioStream& stream, const SoundClip& clip);

    AudioMixer& m_mixer;
    Observer m_observer;
    std::vector<Voice> m_voices;
    std::vector<Pending> m_pending;
    std::vector<f32> m_scratch; ///< frames read from a source on their way to its stream
    SoundHandle m_nextHandle = 1;
    f32 m_masterVolume = 1.0f;
    std::array<f32, static_cast<usize>(SoundCategory::Count)> m_categoryVolumes{1.0f, 1.0f, 1.0f};
    std::array<f32, static_cast<usize>(SoundCategory::Count)> m_categoryScales{1.0f, 1.0f, 1.0f};
    std::array<bool, static_cast<usize>(SoundCategory::Count)> m_categoryPaused{};
};

} // namespace gdl
