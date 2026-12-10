#include <algorithm>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/codec/MoviePlayback.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "Mpeg1TestStream.h"
#include "TestSupport.h"

namespace {

using namespace gdl;

TEST_CASE("an unopened playback is inert", "[codec][movie]") {
    MoviePlayback playback;
    REQUIRE_FALSE(playback.isOpen());
    REQUIRE_FALSE(playback.update(0.1));
    REQUIRE_FALSE(playback.frameChanged());
    REQUIRE(playback.frame().pixels.empty());
    REQUIRE_FALSE(playback.open(test::scratchDirectory("movie-missing") / "none.avi"));
}

TEST_CASE("the Midway logo movie plays through", "[codec][movie][assets]") {
    const auto file = test::assetOrSkip("VQMOVIES/midway.avi");
    MoviePlayback playback;
    REQUIRE(playback.open(file));

    const MovieInfo& info = playback.info();
    REQUIRE(info.width == 512);
    REQUIRE(info.height == 384);
    CHECK_THAT(info.framesPerSecond, Catch::Matchers::WithinAbs(30.0, 0.01));
    REQUIRE(info.frameCount == 240);
    REQUIRE(info.hasAudio);
    REQUIRE(info.audioReady);
    REQUIRE(info.audioChannels == 2);
    REQUIRE(info.audioSampleRate == 48042);

    std::vector<f32> audio;
    bool sawColour = false;
    s32 updates = 0;
    while (playback.update(1.0 / 30.0) && updates < 1000) {
        ++updates;
        playback.takeAudio(audio);
        if (playback.frameChanged()) {
            const Image& frame = playback.frame();
            const Color centre = frame.pixel(frame.width / 2, frame.height / 2);
            sawColour = sawColour || centre != Color::black();
        }
    }
    playback.takeAudio(audio);

    REQUIRE(playback.decodedFrames() == 240);
    REQUIRE(sawColour);
    REQUIRE(audio.size() > 700000);
    REQUIRE(audio.size() < 800000);
    REQUIRE(std::ranges::max(audio) > 0.1f);
    REQUIRE(updates >= 240);
}

TEST_CASE("the story and title movies play through with picture and sound",
          "[codec][movie][assets]") {
    const auto* name = GENERATE("VQMOVIES/OPENING.avi", "VQMOVIES/TITLE2.avi");
    CAPTURE(name);
    const auto file = test::assetOrSkip(name);
    MoviePlayback playback;
    REQUIRE(playback.open(file));
    REQUIRE(playback.info().frameCount > 0);
    REQUIRE(playback.info().hasAudio);
    const u32 expectedFrames = playback.info().frameCount;
    const f64 step = 1.0 / playback.info().framesPerSecond;
    std::vector<f32> audio;
    bool sawColour = false;
    bool finished = false;
    for (u32 update = 0; update < expectedFrames + 10; ++update) {
        const bool playing = playback.update(step);
        playback.takeAudio(audio);
        if (playback.frameChanged()) {
            const Image& frame = playback.frame();
            sawColour =
                sawColour || frame.pixel(frame.width / 2, frame.height / 2) != Color::black();
        }
        if (!playing) {
            finished = true;
            break;
        }
    }
    REQUIRE(finished);
    REQUIRE(playback.decodedFrames() == expectedFrames);
    REQUIRE(sawColour);
    REQUIRE_FALSE(audio.empty());
    REQUIRE(std::ranges::max(audio) > 0.1f);
}

TEST_CASE("a movie's clock starts on its first update and keeps to its sound",
          "[codec][movie][assets][movie-sync]") {
    const auto file = test::assetOrSkip("VQMOVIES/midway.avi");
    MoviePlayback playback;
    REQUIRE(playback.open(file));
    // The first update only starts the clock: the time a level took to load is not play.
    REQUIRE(playback.update(0.5));
    CHECK(playback.playTime() == 0.0);
    CHECK(playback.decodedFrames() == 0);
    // Then it runs on the frame's time: the first frame shows once a frame's time has passed.
    REQUIRE(playback.update(1.0 / 60.0));
    CHECK(playback.decodedFrames() == 0);
    REQUIRE(playback.update(1.0 / 60.0));
    CHECK(playback.decodedFrames() == 1);
    // While the sound advances the picture keeps to it, whatever the frame's time says.
    REQUIRE(playback.update(1.0 / 60.0, 0.5));
    CHECK(playback.playTime() == Catch::Approx(0.5));
    REQUIRE(playback.decodedFrames() == 9); // up to eight frames a call catch up
    // A sound that has not moved on (no device, or finished) leaves the frame's time to run.
    REQUIRE(playback.update(1.0 / 60.0, 0.5));
    CHECK(playback.playTime() == Catch::Approx(0.5 + 1.0 / 60.0));
    // Closing and reopening starts over.
    playback.close();
    REQUIRE(playback.open(file));
    REQUIRE(playback.update(1.0));
    CHECK(playback.playTime() == 0.0);
}

/** A mono sound of `frames` samples, each its own place over `frames`. */
MovieSound rampSound(u32 sampleRate, usize frames) {
    MovieSound sound{sampleRate, 1, {}};
    for (usize i = 0; i < frames; ++i) {
        sound.samples.push_back(static_cast<f32>(i) / static_cast<f32>(frames));
    }
    return sound;
}

TEST_CASE("an MPEG-1 picture plays with the sound kept apart from it", "[codec][movie][mpeg1]") {
    const auto file = test::scratchDirectory("movie-mpeg") / "ramp.m1v";
    writeFile(file, test::mpeg1GreyRamp(6));
    const MovieSound sound = rampSound(8000, 4000);

    MoviePlayback playback;
    REQUIRE(playback.open(file, sound));
    const MovieInfo& info = playback.info();
    CHECK(info.width == 16);
    CHECK(info.height == 16);
    CHECK_THAT(info.framesPerSecond, Catch::Matchers::WithinAbs(30.0, 1e-9));
    CHECK(info.frameCount == 6);
    CHECK(info.hasAudio);
    CHECK(info.audioReady);
    CHECK(info.audioSampleRate == 8000);
    CHECK(info.audioChannels == 1);
    // Black, at the picture's size, until its first frame is due.
    CHECK(playback.frame().width == 16);
    CHECK(playback.frame().pixel(8, 8) == Color::rgba(0, 0, 0));

    std::vector<f32> audio;
    std::vector<u8> greys;
    s32 updates = 0;
    // At twice the picture's rate no update shows more than one frame; the last comes on the
    // update that reports the end.
    for (bool playing = true; playing && updates < 100; ++updates) {
        playing = playback.update(1.0 / 60.0);
        playback.takeAudio(audio);
        if (playback.frameChanged()) {
            greys.push_back(playback.frame().pixel(8, 8).g);
        }
    }
    CHECK(playback.decodedFrames() == 6);
    // Luma 40 to 90 in steps of 10, as grey at studio levels.
    CHECK(greys == std::vector<u8>{28, 40, 51, 63, 75, 86});
    // The whole half second of sound was handed out, in order, within its second's lead.
    CHECK(audio == sound.samples);
}

TEST_CASE("a sound longer than its MPEG-1 picture is handed out a second ahead and no more",
          "[codec][movie][mpeg1]") {
    const auto file = test::scratchDirectory("movie-mpeg-long") / "ramp.m1v";
    writeFile(file, test::mpeg1GreyRamp(3));
    const MovieSound sound = rampSound(8000, 40000);

    MoviePlayback playback;
    REQUIRE(playback.open(file, sound));
    std::vector<f32> audio;
    playback.takeAudio(audio);
    CHECK(audio.size() == 8000);
    while (playback.update(1.0 / 30.0)) {
        playback.takeAudio(audio);
    }
    playback.takeAudio(audio);
    CHECK(audio.size() > 8000);
    CHECK(audio.size() < 10000);
    CHECK(std::equal(audio.begin(), audio.end(), sound.samples.begin()));
    // While the sound plays the picture keeps to it, as a movie with its own sound does.
    REQUIRE(playback.open(file, sound));
    REQUIRE(playback.update(0.0));
    REQUIRE(playback.update(1.0 / 60.0, 0.07));
    CHECK(playback.decodedFrames() == 2);
}

TEST_CASE("an MPEG-1 picture given no sound plays silent", "[codec][movie][mpeg1]") {
    const auto file = test::scratchDirectory("movie-mpeg-silent") / "ramp.m1v";
    writeFile(file, test::mpeg1GreyRamp(2));
    MoviePlayback playback;
    REQUIRE(playback.open(file));
    CHECK_FALSE(playback.info().hasAudio);
    std::vector<f32> audio;
    while (playback.update(1.0 / 30.0)) {
        playback.takeAudio(audio);
    }
    CHECK(audio.empty());
    CHECK(playback.decodedFrames() == 2);
    // A sound of no rate or no samples is no sound either.
    REQUIRE(playback.open(file, MovieSound{0, 1, {0.5f}}));
    CHECK_FALSE(playback.info().hasAudio);
    REQUIRE(playback.open(file, MovieSound{8000, 1, {}}));
    CHECK_FALSE(playback.info().hasAudio);
}

TEST_CASE("an MPEG-1 picture that cannot be read keeps the one before it up",
          "[codec][movie][mpeg1]") {
    // The second of three pictures loses its blocks.
    test::Mpeg1Writer stream;
    stream.sequence(16, 16);
    for (const s32 grey : {60, -1, 200}) {
        stream.picture(1);
        stream.slice(1, 4);
        stream.bits("11");
        if (grey >= 0) {
            stream.flatBlocks(grey - 128);
        }
    }
    const auto file = test::scratchDirectory("movie-mpeg-broken") / "broken.m1v";
    writeFile(file, stream.take());
    MoviePlayback playback;
    REQUIRE(playback.open(file));
    CHECK(playback.info().frameCount == 3);
    s32 updates = 0;
    while (playback.update(1.0 / 30.0) && updates < 100) {
        ++updates;
    }
    CHECK(updates < 100);
    CHECK(playback.frame().pixel(8, 8).g == 214);
}

} // namespace
