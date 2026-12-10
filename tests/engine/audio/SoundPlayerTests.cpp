#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

namespace {

using namespace gdl;
using Catch::Approx;

SoundClip tone(u32 rate, usize frames, f32 value) {
    SoundClip clip;
    clip.sampleRate = rate;
    clip.channels = 1;
    clip.samples.assign(frames, value);
    return clip;
}

constexpr usize kRampFrames = 250; ///< more than a gain ramp at 48 kHz

/** Pulls `frames` stereo frames through the mixer and returns them. */
std::vector<f32> pull(AudioMixer& mixer, usize frames) {
    std::vector<f32> out(frames * 2, 0.0f);
    mixer.mix(out);
    return out;
}

TEST_CASE("one-shot sounds play once and are dropped when drained", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 100, 0.5f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&clip, false, false});
    const SoundHandle handle = player.play(sequence, 1.0f);
    REQUIRE(handle != kNoSound);
    REQUIRE(player.isPlaying(handle));
    REQUIRE(player.voiceCount() == 1);

    std::vector<f32> out = pull(mixer, 100);
    REQUIRE(out[0] == 0.5f);
    REQUIRE(out[199] == 0.5f);
    player.update();
    out = pull(mixer, 10);
    REQUIRE(out[0] == 0.0f);
    player.update();
    REQUIRE_FALSE(player.isPlaying(handle));
    REQUIRE(player.voiceCount() == 0);
}

TEST_CASE("DCS bank levels retain the retail gain curve after category and voice controls",
          "[audio][player][dcs-gain]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 8000, 0.25f);
    SoundSequence sequence;
    sequence.steps.push_back({&clip, false, false});
    sequence.gainCurve = SoundGainCurve::Dcs;
    sequence.volume = 115.0f / 127.0f; // Skorne attack bank level
    player.setCategoryVolume(SoundCategory::Effects, 128.0f / 255.0f);
    const auto handle = player.play(sequence, 224.0f / 255.0f);
    REQUIRE(handle != kNoSound);
    auto out = pull(mixer, 1);
    // (224 * 128 >> 8) * 115 / 127 = 101; the master is -4.2 dB,
    // plus the centered stereo mix's -3 dB. It is not 101/255 amplitude.
    CHECK(out[0] == Approx(0.25f * std::pow(10.0f, -72.0f / 200.0f)));
    player.setVolume(handle, (224.0f / 255.0f) * 0.3f);
    out = pull(mixer, kRampFrames);
    // At 55 units: command 67, options 33, bank 29, master -9.5 dB.
    const f32 distant = 0.25f * std::pow(10.0f, -125.0f / 200.0f);
    CHECK(out.back() == Approx(distant));
    player.setMasterVolume(0.5f); // custom master trim remains linear
    out = pull(mixer, kRampFrames);
    CHECK(out.back() == Approx(distant * 0.5f));
    player.setCategoryVolume(SoundCategory::Effects, 0);
    out = pull(mixer, kRampFrames);
    CHECK(out.back() == 0);
    player.setCategoryVolume(SoundCategory::Effects, 128.0f / 255.0f);
    out = pull(mixer, kRampFrames);
    CHECK(out.back() == Approx(distant * 0.5f));
    player.setVolume(handle, 0);
    out = pull(mixer, kRampFrames);
    CHECK(out.back() == 0);
}

TEST_CASE("a voice's own volume and pan can change while it plays", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 4000, 0.5f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&clip, false, false});
    const SoundHandle handle = player.play(sequence, 1.0f);
    std::vector<f32> out = pull(mixer, 1);
    REQUIRE(out[0] == 0.5f);
    // Each change has slid into place by the end of a ramp.
    player.setVolume(handle, 0.5f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f));
    player.setPan(handle, -1.0f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f * std::numbers::sqrt2_v<f32>).margin(1e-4f));
    REQUIRE(out[out.size() - 1] == Approx(0.0f).margin(1e-4f));
    player.setVolume(99, 0.1f); // unknown handles are ignored
    player.setPan(99, 1.0f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f * std::numbers::sqrt2_v<f32>).margin(1e-4f));
}

TEST_CASE("a chained sound starts when the one before it ends", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip first = tone(48000, 100, 0.5f);
    const SoundClip second = tone(48000, 100, 0.25f);
    SoundSequence a;
    a.steps.push_back(SoundSequenceStep{&first, false, false});
    SoundSequence b;
    b.steps.push_back(SoundSequenceStep{&second, false, false});
    const SoundHandle one = player.play(a);
    const SoundHandle two = player.playAfter(one, b);
    REQUIRE(two != kNoSound);
    REQUIRE(two != one);
    REQUIRE(player.isPlaying(two));
    REQUIRE(player.voiceCount() == 1);

    std::vector<f32> out = pull(mixer, 100);
    REQUIRE(out[0] == 0.5f);
    player.update();
    out = pull(mixer, 10);
    player.update(); // drops the first voice and starts the second
    REQUIRE_FALSE(player.isPlaying(one));
    REQUIRE(player.isPlaying(two));
    REQUIRE(player.voiceCount() == 1);
    out = pull(mixer, 100);
    REQUIRE(out[0] == 0.25f);

    // Chaining after nothing starts at once; a stopped chain never starts.
    const SoundHandle three = player.playAfter(kNoSound, a);
    REQUIRE(player.voiceCount() == 2);
    const SoundHandle four = player.playAfter(three, b);
    REQUIRE(player.isPlaying(four));
    player.stop(four);
    REQUIRE_FALSE(player.isPlaying(four));
    const SoundHandle five = player.playAfter(three, b);
    player.stopAll();
    REQUIRE_FALSE(player.isPlaying(five));
    REQUIRE(player.playAfter(three, SoundSequence{}) == kNoSound);
}

TEST_CASE("a chained sound keeps the pan it was given while it waited", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip first = tone(48000, 100, 0.5f);
    const SoundClip second = tone(48000, 4000, 0.5f);
    SoundSequence a;
    a.steps.push_back(SoundSequenceStep{&first, false, false});
    SoundSequence b;
    b.steps.push_back(SoundSequenceStep{&second, false, false});
    const SoundHandle one = player.play(a);
    const SoundHandle two = player.playAfter(one, b);
    player.setPan(two, -1.0f);
    pull(mixer, 100);
    player.update();
    pull(mixer, 10);
    player.update(); // the second starts, already to the left
    REQUIRE(player.isPlaying(two));
    const std::vector<f32> out = pull(mixer, 1);
    CHECK(out[0] == Approx(0.5f * std::numbers::sqrt2_v<f32>).margin(1e-4f));
    CHECK(out[1] == Approx(0.0f).margin(1e-4f));
}

TEST_CASE("a held category keeps its voices where they are, silent, and a chained line waits",
          "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip first = tone(48000, 100, 0.5f);
    const SoundClip second = tone(48000, 100, 0.25f);
    SoundSequence a;
    a.steps.push_back(SoundSequenceStep{&first, false, false});
    SoundSequence b;
    b.steps.push_back(SoundSequenceStep{&second, false, false});
    const SoundClip longTone = tone(48000, 1000, 0.5f);
    SoundSequence music;
    music.steps.push_back(SoundSequenceStep{&longTone, false, false});
    const SoundHandle line = player.play(a);
    const SoundHandle next = player.playAfter(line, b);
    const SoundHandle song = player.play(music, 1.0f, SoundCategory::Music);
    std::vector<f32> out = pull(mixer, 10);
    REQUIRE(out[0] == 1.0f); // both tones
    player.setCategoryPaused(SoundCategory::Effects, true);
    for (s32 i = 0; i < 20; ++i) {
        out = pull(mixer, 10);
        player.update();
    }
    // Only the music sounds; the line neither ends nor lets its follower start.
    REQUIRE(out[0] == 0.5f);
    REQUIRE(player.isPlaying(line));
    REQUIRE(player.isPlaying(next));
    REQUIRE(player.isPlaying(song));
    player.setCategoryPaused(SoundCategory::Effects, false);
    out = pull(mixer, 10);
    REQUIRE(out[0] == 1.0f); // the line goes on from where it was held
    for (s32 i = 0; i < 12; ++i) {
        out = pull(mixer, 10);
        player.update();
    }
    REQUIRE_FALSE(player.isPlaying(line));
    REQUIRE(player.isPlaying(next));
}

TEST_CASE("category and master volumes scale voices, live and on start", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 4000, 1.0f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&clip, false, false});
    player.setCategoryVolume(SoundCategory::Music, 0.5f);
    REQUIRE(player.categoryVolume(SoundCategory::Music) == 0.5f);
    REQUIRE(player.categoryVolume(SoundCategory::Effects) == 1.0f);

    player.play(sequence, 0.5f, SoundCategory::Music);
    std::vector<f32> out = pull(mixer, 10);
    REQUIRE(out[0] == 0.25f);

    player.setMasterVolume(0.5f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.125f));

    player.setCategoryVolume(SoundCategory::Music, 1.0f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f));
}

TEST_CASE("movie cues have an independent live volume and are not ducked with music",
          "[audio][player][movie-volume]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 4000, 1.0f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&clip, false, false});
    player.setCategoryVolume(SoundCategory::Effects, 0);
    player.setCategoryVolume(SoundCategory::Music, 0);
    player.setCategoryScale(SoundCategory::Music, 0);
    player.play(sequence, 0.5f, SoundCategory::Movie);
    auto out = pull(mixer, 10);
    CHECK(out[0] == Approx(0.5f));
    player.setCategoryVolume(SoundCategory::Movie, 0.25f);
    out = pull(mixer, kRampFrames);
    CHECK(out[out.size() - 2] == Approx(0.125f));
    player.setCategoryVolume(SoundCategory::Movie, 0);
    out = pull(mixer, kRampFrames);
    CHECK(out[out.size() - 2] == Approx(0));
}

TEST_CASE("a category's scale ducks its voices under the volume the player set",
          "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip clip = tone(48000, 4000, 1.0f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&clip, false, false});
    player.setCategoryVolume(SoundCategory::Music, 0.5f);
    player.play(sequence, 0.5f, SoundCategory::Music);
    player.play(sequence, 0.25f, SoundCategory::Effects);
    std::vector<f32> out = pull(mixer, 10);
    REQUIRE(out[0] == Approx(0.5f));

    player.setCategoryScale(SoundCategory::Music, 0.0f);
    REQUIRE(player.categoryScale(SoundCategory::Music) == 0.0f);
    REQUIRE(player.categoryVolume(SoundCategory::Music) == 0.5f);
    REQUIRE(player.categoryScale(SoundCategory::Effects) == 1.0f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f));

    // The scale rides over a volume change and is undone without touching it.
    player.setCategoryVolume(SoundCategory::Music, 1.0f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f));
    player.setCategoryScale(SoundCategory::Music, 1.5f);
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.75f));
    REQUIRE(player.categoryScale(SoundCategory::Music) == 1.0f);
    REQUIRE(player.categoryVolume(SoundCategory::Music) == 1.0f);
}

TEST_CASE("looping sequences keep feeding and stop on request", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip intro = tone(48000, 48000, 0.25f);
    const SoundClip loop = tone(48000, 48000, 0.75f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&intro, false, false});
    sequence.steps.push_back(SoundSequenceStep{&loop, true, true});
    sequence.volume = 1.0f;
    const SoundHandle handle = player.play(sequence, 1.0f);
    REQUIRE(sequence.loops());

    std::vector<f32> out = pull(mixer, 48000);
    REQUIRE(out[0] == 0.25f);
    for (s32 second = 0; second < 5; ++second) {
        player.update();
        out = pull(mixer, 48000);
        REQUIRE(out[0] == 0.75f);
        REQUIRE(out[usize{2} * 47999] == 0.75f);
    }
    REQUIRE(player.isPlaying(handle));
    player.stop(handle);
    player.update();
    REQUIRE_FALSE(player.isPlaying(handle));
    // Stopped, it fades away within a ramp and is then gone.
    out = pull(mixer, 1000);
    REQUIRE(out[0] < 0.75f);
    REQUIRE(out[0] > 0.7f);
    REQUIRE(out[usize{2} * 999] == 0.0f);
    player.update();
    REQUIRE(player.voiceCount() == 0);
}

/** A source of `total` frames of one value, counting how often it starts over. */
class ToneSource final : public StreamSource {
public:
    ToneSource(usize total, f32 value) : m_total(total), m_value(value) {}
    AudioStreamDesc desc() const override { return AudioStreamDesc{48000, 1}; }
    bool read(std::vector<f32>& out, usize frames) override {
        largestRequest = std::max(largestRequest, frames);
        ++requests;
        if (m_read >= m_total) {
            return false;
        }
        const usize count = std::min(frames, m_total - m_read);
        out.insert(out.end(), count, m_value);
        m_read += count;
        return true;
    }
    void rewind() override {
        m_read = 0;
        ++rewinds;
    }
    s32 rewinds = 0;
    usize largestRequest = 0;
    usize requests = 0;

private:
    usize m_total;
    f32 m_value;
    usize m_read = 0;
};

TEST_CASE("stream refills distribute decode work while retaining lookahead and continuous audio",
          "[audio][player][stream-refill]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    auto source = std::make_shared<ToneSource>(48000 * 4, 0.25f);
    const SoundHandle handle = player.playStream(source, false);
    REQUIRE(handle != kNoSound);
    CHECK(source->largestRequest == 800);
    CHECK(source->requests == 90); // unchanged 1.5-second startup lookahead
    for (u32 tick = 0; tick < 120; ++tick) {
        const auto out = pull(mixer, 800);
        CHECK(std::ranges::all_of(out, [](f32 value) { return value == 0.25f; }));
        const usize before = source->requests;
        player.update();
        CHECK(source->requests - before <= 2);
    }
    CHECK(source->largestRequest == 800);
    CHECK(player.isPlaying(handle));
}

TEST_CASE("stream sources play ahead of the mixer, looping or ending", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    REQUIRE(player.playStream(nullptr, false) == kNoSound);

    // One second of tone, once: it drains after a second and the voice goes.
    auto once = std::make_shared<ToneSource>(48000, 0.5f);
    const SoundHandle single = player.playStream(once, false, 1.0f, SoundCategory::Music);
    REQUIRE(single != kNoSound);
    REQUIRE(player.voiceCount() == 1);
    std::vector<f32> out = pull(mixer, 24000);
    REQUIRE(out[0] == 0.5f);
    player.update();
    out = pull(mixer, 24000);
    REQUIRE(out[usize{2} * 23999] == 0.5f);
    player.update();
    out = pull(mixer, 100);
    REQUIRE(out[0] == 0.0f);
    player.update();
    REQUIRE_FALSE(player.isPlaying(single));
    REQUIRE(once->rewinds == 0);

    // Looping, the same source starts over every second and follows the music volume.
    auto loop = std::make_shared<ToneSource>(48000, 0.5f);
    const SoundHandle music = player.playStream(loop, true, 1.0f, SoundCategory::Music);
    for (s32 second = 0; second < 4; ++second) {
        player.update();
        out = pull(mixer, 48000);
        REQUIRE(out[0] == 0.5f);
        REQUIRE(out[usize{2} * 47999] == 0.5f);
    }
    REQUIRE(loop->rewinds >= 3);
    player.setCategoryVolume(SoundCategory::Music, 0.5f);
    player.update();
    out = pull(mixer, kRampFrames);
    REQUIRE(out[out.size() - 2] == Approx(0.25f));
    REQUIRE(player.isPlaying(music));
    player.stop(music);
    player.update();
    REQUIRE_FALSE(player.isPlaying(music));
}

TEST_CASE("clips at another rate are resampled into the voice", "[audio][player]") {
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const SoundClip first = tone(24000, 240, 0.5f);
    const SoundClip second = tone(12000, 120, 1.0f);
    SoundSequence sequence;
    sequence.steps.push_back(SoundSequenceStep{&first, false, false});
    sequence.steps.push_back(SoundSequenceStep{&second, false, false});
    REQUIRE(player.play(sequence, 0.5f) != kNoSound);
    std::vector<f32> out = pull(mixer, 480 + 480);
    REQUIRE(out[0] == 0.25f);
    REQUIRE(out[usize{2} * 470] == 0.25f);
    REQUIRE(out[usize{2} * 500] == 0.5f);
    REQUIRE(out[usize{2} * 950] == 0.5f);

    const SoundSequence empty;
    REQUIRE(player.play(empty, 1.0f) == kNoSound);
    player.stopAll();
    player.update();
    REQUIRE(player.voiceCount() == 0);
}

} // namespace
