#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/ClipStream.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/StreamPlaylist.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace {
using namespace gdl;

/** A clip of `samples`, interleaved over `channels`, at 11025 Hz. */
SoundClip clipOf(std::vector<f32> samples, u32 channels = 1) {
    return {.sampleRate = 11025, .channels = channels, .samples = std::move(samples)};
}
} // namespace

TEST_CASE("a clip played as a stream reads its frames in pieces, then nothing",
          "[audio][stream][clip-stream]") {
    ClipStream stream(clipOf({1, -1, 2, -2, 3, -3}, 2));
    CHECK(stream.desc().sampleRate == 11025);
    CHECK(stream.desc().channels == 2);
    std::vector<f32> out;
    CHECK(stream.read(out, 2));
    CHECK(out == std::vector<f32>{1, -1, 2, -2});
    // Asked for more than is left, it gives what is left.
    CHECK(stream.read(out, 5));
    CHECK(out == std::vector<f32>{1, -1, 2, -2, 3, -3});
    CHECK_FALSE(stream.read(out, 1));
    CHECK(out.size() == 6);
    // Rewound, it starts over.
    stream.rewind();
    std::vector<f32> again;
    CHECK(stream.read(again, 1));
    CHECK(again == std::vector<f32>{1, -1});
}

TEST_CASE("an empty clip played as a stream reads nothing", "[audio][stream][clip-stream]") {
    ClipStream stream(clipOf({}));
    std::vector<f32> out;
    CHECK_FALSE(stream.read(out, 4));
    CHECK(out.empty());
}

TEST_CASE("clips played as a playlist's parts play in turn, the last repeating",
          "[audio][stream][clip-stream]") {
    std::vector<std::unique_ptr<StreamSource>> parts;
    parts.push_back(std::make_unique<ClipStream>(clipOf({1, 2, 3})));
    parts.push_back(std::make_unique<ClipStream>(clipOf({4, 5})));
    StreamPlaylist playlist(std::move(parts));
    std::vector<f32> out;
    while (out.size() < 9) {
        REQUIRE(playlist.read(out, 2));
    }
    CHECK(out == std::vector<f32>{1, 2, 3, 4, 5, 4, 5, 4, 5});
    playlist.rewind();
    out.clear();
    CHECK(playlist.read(out, 4));
    CHECK(out == std::vector<f32>{1, 2, 3});
}
