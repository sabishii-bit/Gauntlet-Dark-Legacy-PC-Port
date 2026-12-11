#include <algorithm>
#include <memory>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "FakeSoundtracks.h"
#include "game/audio/MenuMusic.h"
#include "game/config/GameConfig.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr f32 kOwnLevel = 0.5f;            ///< Dark Legacy's music, as loud as a test hears it
constexpr f32 kToneLevel = 0.25f;          ///< every other soundtrack's
constexpr usize kRampFrames = 250;         ///< more than a gain ramp at 48 kHz
constexpr usize kListenFrames = 1000;      ///< what a test listens to at a time
constexpr std::string_view kFake = "fake"; ///< a soundtrack of the test's own

/** Dark Legacy's own music as a test plays it: one looping clip of a level tone. */
struct OwnMusic {
    SoundClip clip;
    SoundSequence sequence;

    OwnMusic() {
        clip.sampleRate = test::ToneTrack::kRate;
        clip.channels = 1;
        clip.samples.assign(4800, kOwnLevel);
        sequence.steps.push_back({.clip = &clip, .loopStart = true, .loopBack = true});
    }
};

/** A player with Dark Legacy's music and the tracks of soundtracks `fake` and `other`. */
struct Front {
    AudioMixer mixer{test::ToneTrack::kRate};
    SoundPlayer player{mixer};
    OwnMusic own;
    std::shared_ptr<test::ToneTrack> fake = std::make_shared<test::ToneTrack>(kToneLevel);
    std::shared_ptr<test::ToneTrack> other = std::make_shared<test::ToneTrack>(kToneLevel);
    MenuMusic music;

    void start(std::string_view heard) {
        music.start(player, &own.sequence,
                    {{.id = std::string(kFake), .stream = fake}, {.id = "other", .stream = other}},
                    heard);
    }

    /** The next `frames` mixed, each sample alike, or -1 where they differ. */
    f32 listen(usize frames = kListenFrames) {
        std::vector<f32> out(frames * 2, 0.0f);
        mixer.mix(out);
        player.update();
        return std::ranges::all_of(out, [&](f32 sample) { return sample == out.front(); })
                   ? out.front()
                   : -1.0f;
    }
    /** What is heard once a change of volume has had its ramp. */
    f32 settled() {
        listen(kRampFrames);
        return listen();
    }
};
} // namespace

TEST_CASE("every menu track starts in one call, and only the one chosen is heard",
          "[audio][menu-music]") {
    Front front;
    front.start(kFake);
    CHECK(front.player.voiceCount() == 3);
    CHECK(front.music.playing());
    CHECK(front.music.heard() == kFake);
    CHECK(front.player.isPlaying(front.music.heardHandle()));
    // Each is read as it starts, heard or not.
    CHECK(front.fake->counts->frames > 0);
    CHECK(front.other->counts->frames > 0);
    CHECK(front.listen() == kToneLevel);

    Front own;
    own.start(kDarkLegacySoundtrack);
    CHECK(own.player.voiceCount() == 3);
    CHECK(own.music.heard() == kDarkLegacySoundtrack);
    CHECK(own.listen() == kOwnLevel);
}

TEST_CASE("a switch of menu music keeps every voice where it has come to, nothing started again",
          "[audio][menu-music]") {
    Front front;
    front.start(kDarkLegacySoundtrack);
    const SoundHandle own = front.music.heardHandle();
    CHECK(front.listen() == kOwnLevel);
    const usize fakeRead = front.fake->counts->frames;
    const usize otherRead = front.other->counts->frames;

    front.music.choose(front.player, kFake);
    CHECK(front.music.heard() == kFake);
    const SoundHandle fake = front.music.heardHandle();
    CHECK(fake != own);
    CHECK(front.settled() == kToneLevel);
    // Each goes on from where it was, and is read on, heard or not.
    CHECK(front.player.voiceCount() == 3);
    CHECK(front.fake->counts->rewinds == 0);
    CHECK(front.other->counts->rewinds == 0);
    CHECK(front.fake->counts->frames > fakeRead);
    CHECK(front.other->counts->frames > otherRead);
    CHECK(front.player.isPlaying(own));

    // Asked the same again, nothing changes; back again, the same voices are heard.
    front.music.choose(front.player, kFake);
    CHECK(front.music.heardHandle() == fake);
    front.music.choose(front.player, kDarkLegacySoundtrack);
    CHECK(front.music.heardHandle() == own);
    CHECK(front.settled() == kOwnLevel);
    front.music.choose(front.player, kFake);
    CHECK(front.music.heardHandle() == fake);
    CHECK(front.player.voiceCount() == 3);
}

TEST_CASE("menu music no soundtrack plays leaves Dark Legacy's heard", "[audio][menu-music]") {
    Front front;
    // A track with no stream is left out, and Dark Legacy's is heard in its place.
    front.music.start(front.player, &front.own.sequence,
                      {{.id = std::string(kFake), .stream = front.fake}, {.id = "silent"}},
                      "silent");
    CHECK(front.player.voiceCount() == 2);
    CHECK(front.music.heard() == kDarkLegacySoundtrack);
    CHECK(front.listen() == kOwnLevel);
    front.music.choose(front.player, "future");
    CHECK(front.music.heard() == kDarkLegacySoundtrack);
    front.music.choose(front.player, kFake);
    CHECK(front.music.heard() == kFake);
    CHECK(front.settled() == kToneLevel);
}

TEST_CASE("a heard menu track that stops gives way to Dark Legacy's at the next choice",
          "[audio][menu-music]") {
    Front front;
    front.start(kFake);
    front.player.stop(front.music.heardHandle());
    front.music.choose(front.player, kFake);
    CHECK(front.music.heard() == kDarkLegacySoundtrack);
    CHECK(front.settled() == kOwnLevel);
    CHECK(front.player.voiceCount() == 2);
}

TEST_CASE("handing the menu music over stops all but the voice heard, which plays on",
          "[audio][menu-music]") {
    Front front;
    front.start(kFake);
    const SoundHandle heard = front.music.heardHandle();
    CHECK(front.music.handOver(front.player) == heard);
    CHECK_FALSE(front.music.playing());
    CHECK(front.music.heardHandle() == kNoSound);
    CHECK(front.music.heard().empty());
    CHECK(front.player.isPlaying(heard));
    CHECK(front.settled() == kToneLevel);
    CHECK(front.player.voiceCount() == 1);
    // Nothing is left for it to touch.
    front.music.choose(front.player, kDarkLegacySoundtrack);
    front.music.stop(&front.player);
    CHECK(front.player.isPlaying(heard));
}

TEST_CASE("stopping the menu music stops every voice; forgetting it stops none",
          "[audio][menu-music]") {
    Front front;
    front.start(kFake);
    front.music.stop(&front.player);
    CHECK_FALSE(front.music.playing());
    CHECK(front.settled() == 0.0f);
    CHECK(front.player.voiceCount() == 0);

    Front forgotten;
    forgotten.start(kFake);
    forgotten.music.stop(nullptr);
    CHECK_FALSE(forgotten.music.playing());
    CHECK(forgotten.listen() == kToneLevel);
    CHECK(forgotten.player.voiceCount() == 3);
}

TEST_CASE("menu music with nothing to choose among does nothing", "[audio][menu-music]") {
    Front front;
    front.music.choose(front.player, kFake);
    CHECK_FALSE(front.music.playing());
    CHECK(front.music.heardHandle() == kNoSound);
    // Without Dark Legacy's own, it is the one heard there that is silent.
    front.music.start(front.player, nullptr, {{.id = std::string(kFake), .stream = front.fake}},
                      kDarkLegacySoundtrack);
    CHECK(front.player.voiceCount() == 1);
    CHECK(front.music.heard().empty());
    CHECK(front.listen() == 0.0f);
    front.music.choose(front.player, kFake);
    CHECK(front.music.heard() == kFake);
    CHECK(front.settled() == kToneLevel);
}
