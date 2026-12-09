#include <array>
#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

#include "expansions/shared/app/LegendsWorldMusic.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** A track of one endless level, which counts what is read of it. */
class ToneTrack final : public StreamSource {
public:
    explicit ToneTrack(f32 level, u32 sampleRate = 48000)
        : m_level(level), m_sampleRate(sampleRate) {}
    AudioStreamDesc desc() const override { return {.sampleRate = m_sampleRate, .channels = 2}; }
    bool read(std::vector<f32>& out, usize frames) override {
        out.insert(out.end(), frames * 2, m_level);
        m_read += frames;
        return true;
    }
    void rewind() override { ++m_rewinds; }
    usize framesRead() const { return m_read; }
    s32 rewinds() const { return m_rewinds; }

private:
    f32 m_level;
    u32 m_sampleRate;
    usize m_read = 0;
    s32 m_rewinds = 0;
};

struct World {
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    std::shared_ptr<ToneTrack> own = std::make_shared<ToneTrack>(0.5f);
    std::shared_ptr<ToneTrack> other = std::make_shared<ToneTrack>(0.25f);
    std::shared_ptr<ToneTrack> quiet = std::make_shared<ToneTrack>(0.8f);
    LegendsWorldMusic music;

    /** What the mixer puts out once its gain ramps have settled. */
    f32 heard() {
        std::array<f32, 1024> output{};
        mixer.mix(output);
        mixer.mix(output);
        return output.back();
    }
    /** Plays the queued sound out and feeds the streams again. */
    void drain() {
        std::array<f32, 4096> output{};
        for (s32 i = 0; i < 40; ++i) {
            mixer.mix(output);
        }
        player.update();
    }
    bool start() {
        return music.start(player, {{.id = "own", .stream = own, .volume = 1.0f},
                                    {.id = "other", .stream = other, .volume = 1.0f},
                                    {.id = "quiet", .stream = quiet, .volume = 0.5f}});
    }
};
} // namespace

TEST_CASE("a Legends world's tracks set out together, its own heard until another is chosen",
          "[legends][legends-world-music]") {
    World f;
    CHECK_FALSE(f.music.playing());
    CHECK(f.music.game().empty());
    CHECK(f.music.heard().empty());
    REQUIRE(f.start());
    CHECK(f.music.playing());
    CHECK(f.music.game() == "own");
    CHECK(f.music.heard() == "own");
    CHECK(f.player.voiceCount() == 3);
    CHECK(f.heard() == Catch::Approx(0.5f));
    // All of them move on, heard or not.
    const usize before = f.other->framesRead();
    f.drain();
    CHECK(f.other->framesRead() > before);
    CHECK(f.other->framesRead() == f.own->framesRead());
    CHECK(f.quiet->framesRead() == f.own->framesRead());

    // Another is heard from where it has come to, at the loudness it was given; nothing starts
    // again and the rest play on.
    f.music.choose(f.player, "other");
    CHECK(f.music.heard() == "other");
    CHECK(f.heard() == Catch::Approx(0.25f));
    f.music.choose(f.player, "quiet");
    CHECK(f.music.heard() == "quiet");
    CHECK(f.heard() == Catch::Approx(0.4f));
    CHECK(f.player.voiceCount() == 3);
    CHECK(f.own->rewinds() == 0);
    CHECK(f.other->rewinds() == 0);
    f.drain();
    CHECK(f.own->framesRead() == f.other->framesRead());
    // One that names no track here is the world's own, and so is its own name.
    f.music.choose(f.player, "elsewhere");
    CHECK(f.music.heard() == "own");
    CHECK(f.heard() == Catch::Approx(0.5f));
    f.music.choose(f.player, "other");
    f.music.choose(f.player, "own");
    CHECK(f.music.heard() == "own");
    CHECK(f.heard() == Catch::Approx(0.5f));
    // Forgotten, nothing is named; the player stops what it plays.
    f.music.clear();
    CHECK_FALSE(f.music.playing());
    CHECK(f.music.heard().empty());
    f.music.choose(f.player, "other"); // nothing to choose among
    CHECK(f.music.heard().empty());
}

TEST_CASE("a Legends world without its own track plays none, and leaves out what will not play",
          "[legends][legends-world-music]") {
    World f;
    // The world's own will not play: nothing is started for it.
    CHECK_FALSE(f.music.start(f.player, {{.id = "own", .stream = nullptr, .volume = 1.0f},
                                         {.id = "other", .stream = f.other, .volume = 1.0f}}));
    CHECK_FALSE(f.music.playing());
    CHECK(f.player.voiceCount() == 0);
    // Another that will not play is left out, and choosing it is the world's own.
    const auto mute = std::make_shared<ToneTrack>(1.0f, 0);
    REQUIRE(f.music.start(f.player, {{.id = "own", .stream = f.own, .volume = 1.0f},
                                     {.id = "mute", .stream = mute, .volume = 1.0f},
                                     {.id = "other", .stream = f.other, .volume = 1.0f}}));
    CHECK(f.player.voiceCount() == 2);
    f.music.choose(f.player, "mute");
    CHECK(f.music.heard() == "own");
    f.music.choose(f.player, "other");
    CHECK(f.music.heard() == "other");
    // Started again, the choice is the world's own once more.
    REQUIRE(f.start());
    CHECK(f.music.heard() == "own");
}
