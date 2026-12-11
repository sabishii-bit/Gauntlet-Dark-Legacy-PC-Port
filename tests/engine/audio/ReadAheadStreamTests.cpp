#include <algorithm>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/AudioStream.h"
#include "engine/audio/ReadAheadStream.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace {
using namespace gdl;

/** A mono source whose every frame is its own number, `length` of them (endless at zero), that
 * counts what is asked of it. */
class Counting final : public StreamSource {
public:
    explicit Counting(u32 rate, usize length = 0) : m_rate(rate), m_length(length) {}

    AudioStreamDesc desc() const override { return {.sampleRate = m_rate, .channels = 1}; }
    bool read(std::vector<f32>& out, usize frames) override {
        ++reads;
        usize count = frames;
        if (m_length != 0) {
            count = std::min(frames, m_length - m_next);
        }
        for (usize i = 0; i < count; ++i) {
            out.push_back(static_cast<f32>(m_next++));
        }
        return count != 0;
    }
    void rewind() override {
        m_next = 0;
        ++rewinds;
    }

    u32 reads = 0;
    u32 rewinds = 0;

private:
    u32 m_rate;
    usize m_length;
    usize m_next = 0;
};

/** The frames 0 to `count` - 1, as a Counting source gives them. */
std::vector<f32> numbered(usize count, usize from = 0) {
    std::vector<f32> out;
    for (usize i = from; i < from + count; ++i) {
        out.push_back(static_cast<f32>(i));
    }
    return out;
}
} // namespace

TEST_CASE("a stream read ahead serves its opening without reading the source, then reads on",
          "[audio][stream][read-ahead]") {
    auto source = std::make_shared<Counting>(600);
    ReadAheadStream stream(source);
    CHECK(stream.desc().sampleRate == 600);
    stream.readAhead(0.5);
    // Read as a player feeds a voice: ten frames, a sixtieth of a second, at a time.
    CHECK(source->reads == 30);
    CHECK(stream.framesAhead() == 300);

    std::vector<f32> out;
    CHECK(stream.read(out, 250));
    CHECK(stream.read(out, 250));
    CHECK(out == numbered(300));
    CHECK(source->reads == 30);
    CHECK(stream.framesAhead() == 0);
    // Past the opening, the source is read on from where it was left.
    CHECK(stream.read(out, 5));
    CHECK(out == numbered(305));
    CHECK(source->reads == 31);
}

TEST_CASE("a stream is read ahead once until it is rewound", "[audio][stream][read-ahead]") {
    auto source = std::make_shared<Counting>(600);
    ReadAheadStream stream(source);
    stream.readAhead(0.1);
    stream.readAhead(0.1);
    CHECK(source->reads == 6);
    std::vector<f32> out;
    CHECK(stream.read(out, 100));
    stream.readAhead(0.1);
    CHECK(source->reads == 6);

    stream.rewind();
    CHECK(source->rewinds == 1);
    CHECK(stream.framesAhead() == 0);
    stream.readAhead(0.1);
    CHECK(stream.framesAhead() == 60);
    std::vector<f32> again;
    CHECK(stream.read(again, 60));
    CHECK(again == numbered(60));
}

TEST_CASE("a source that runs out while read ahead ends once its opening is served",
          "[audio][stream][read-ahead]") {
    auto source = std::make_shared<Counting>(600, 25);
    ReadAheadStream stream(source);
    stream.readAhead(1.0);
    CHECK(stream.framesAhead() == 25);
    const u32 reads = source->reads;
    std::vector<f32> out;
    CHECK(stream.read(out, 100));
    CHECK(out == numbered(25));
    CHECK_FALSE(stream.read(out, 100));
    CHECK(source->reads == reads);
    // Rewound, it plays from the source again.
    stream.rewind();
    std::vector<f32> again;
    CHECK(stream.read(again, 10));
    CHECK(again == numbered(10));
}

TEST_CASE("a stream not read ahead, or without a rate, reads straight from its source",
          "[audio][stream][read-ahead]") {
    auto source = std::make_shared<Counting>(600);
    ReadAheadStream stream(source);
    std::vector<f32> out;
    CHECK(stream.read(out, 4));
    CHECK(out == numbered(4));
    CHECK(source->reads == 1);

    auto silent = std::make_shared<Counting>(0);
    ReadAheadStream unplayable(silent);
    unplayable.readAhead(1.0);
    CHECK(silent->reads == 0);
    CHECK(unplayable.framesAhead() == 0);
}

TEST_CASE("a stream read ahead by a player's lookahead starts on that player with nothing decoded",
          "[audio][stream][read-ahead]") {
    // Rates a sixtieth of a second divides evenly and rates it does not.
    for (const u32 rate : {48000U, 32000U, 11025U}) {
        auto source = std::make_shared<Counting>(rate);
        auto stream = std::make_shared<ReadAheadStream>(source);
        stream->readAhead(SoundPlayer::kLookaheadSeconds);
        const u32 reads = source->reads;
        AudioMixer mixer(48000);
        SoundPlayer player(mixer);
        CHECK(player.playStream(stream, true) != kNoSound);
        CHECK(source->reads == reads);
        // Played, it reads on as the voice goes.
        std::vector<f32> out(9600, 0.0f);
        mixer.mix(out);
        player.update();
        CHECK(source->reads > reads);
    }
}
