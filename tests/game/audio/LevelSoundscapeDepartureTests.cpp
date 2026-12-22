#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "TestSupport.h"
#include "fixtures/NativeSoundBank.h"
#include "game/audio/LevelSoundscape.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct NarrationFixture {
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    SceneSoundEvents events;
    SoundSet character;
    LevelSoundscape level;
    std::vector<SoundHandle> plays;
    SoundPlayer::Capture capture{&player, [this](const SoundPlayer::Event& event) {
                                     if (event.kind == SoundPlayer::Event::Kind::Play) {
                                         plays.push_back(event.handle);
                                     }
                                 }};

    NarrationFixture() {
        const auto root = test::scratchDirectory("narration-departure");
        const std::array<test::NativeSoundSample, 1> samples{
            {{48000, std::vector<s16>(48000, 4096)}}};
        constexpr std::string_view kBank = R"({"sounds":[
            {"index":0,"name":"LINE","id":0,"duration":1,"volume":127,"duck":0,"priority":0,
            "sequence":[{"sample":0,"loopStart":false,"loopBack":false}]},
            {"index":1,"name":"S_POJO2","id":0,"duration":1,"volume":127,"duck":0,"priority":0,
            "sequence":[{"sample":0,"loopStart":false,"loopBack":false}]}]})";
        test::writeNativeSoundBank(root / "audio/VOICE1", kBank, samples);
        REQUIRE(character.load(root / "audio/VOICE1"));
        level.open(root, &player, nullptr);
        events.open(1, &player);
        level.recordTo(&events);
    }

    ~NarrationFixture() { level.close(); }
    NarrationFixture(const NarrationFixture&) = delete;
    NarrationFixture& operator=(const NarrationFixture&) = delete;
    NarrationFixture(NarrationFixture&&) = delete;
    NarrationFixture& operator=(NarrationFixture&&) = delete;

    void name(s32 seat, bool pojo = false) {
        const std::array lines{std::string_view{"LINE"}};
        REQUIRE(level.announce(character, "LINE", pojo, lines, LevelSoundscape::kAlwaysRoom,
                               AnnouncementSubject{1, 1, pojo, seat}));
    }
};

TEST_CASE(
    "a departure cuts queued name and phrase together without releasing the next speaker early",
    "[soundscape][departure][scene-sound-events]") {
    NarrationFixture f;
    f.events.beginTick(1);
    {
        auto scope = f.events.scoped({34, 1, 1, 0}, 1);
        f.level.queueNarration("LINE");
        f.name(1);
        f.name(2);
        f.name(1, true);
    }
    const std::array journal{f.events.endTick()};
    const auto presented = f.events.reconcile(1, journal);
    REQUIRE(presented);
    f.events.dispatch(presented);
    REQUIRE(f.plays.size() == 7);
    REQUIRE(f.level.narrationBacklog() == 7);
    REQUIRE(f.player.voiceCount() == 1);

    LevelSoundscape::LocalSnapshot original;
    f.level.saveLocal(original);
    f.level.forgetAnnouncements(1);
    CHECK(f.level.narrationBacklog() == 3);
    REQUIRE(f.level.restoreLocal(original));
    f.level.servicePresentation(0);
    CHECK(f.level.narrationBacklog() == 7);
    CHECK(f.player.isPlaying(f.plays[1]));

    f.level.forgetAnnouncements(1);
    f.level.forgetAnnouncements(1);
    CHECK(f.level.narrationBacklog() == 3);
    CHECK(f.player.isPlaying(f.plays[1]));
    f.level.servicePresentation(0);
    f.player.update();
    CHECK(f.player.voiceCount() == 1);
    for (usize i = 0; i < f.plays.size(); ++i) {
        const bool retained = i == 0 || i == 3 || i == 4;
        CHECK(f.player.isPlaying(f.plays[i]) == retained);
    }

    f.events.beginTick(2);
    {
        auto scope = f.events.scoped({34, 1, 1, 0}, 1);
        f.level.queueNarration("LINE");
    }
    const auto next = f.events.endTick();
    REQUIRE(next.events.size() == 1);
    CHECK(next.events.front().payload.after == SoundCueToken{journal.front().events[4].id});
}

TEST_CASE("after natural queue progress a departure still removes only that seat's pending cues",
          "[soundscape][departure][native-equality]") {
    NarrationFixture f;
    f.events.beginTick(1);
    {
        auto scope = f.events.scoped({34, 1, 1, 0}, 1);
        f.name(2);
        f.name(1);
        f.name(2);
    }
    const auto journal = f.events.endTick();
    REQUIRE(journal.events.size() == 6);
    f.level.updateNarration(2.0f);
    f.level.forgetAnnouncements(1);
    CHECK(f.level.narrationBacklog() == 2);
    LevelSoundscape::LocalSnapshot retained;
    f.level.saveLocal(retained);
    NativeStateDigest saved;
    REQUIRE(f.level.appendLocalDigest(saved, retained));
    NativeStateDigest live;
    REQUIRE(f.level.appendNativeDigest(live));
    CHECK(live.finish() == saved.finish());
    f.level.forgetAnnouncements(2);
    CHECK(f.level.narrationBacklog() == 0);
    f.events.beginTick(2);
    {
        auto scope = f.events.scoped({34, 1, 1, 0}, 1);
        f.level.queueNarration("LINE");
    }
    const auto next = f.events.endTick();
    REQUIRE(next.events.size() == 1);
    CHECK(next.events.front().payload.after == SoundCueToken{journal.events[1].id});
}
}
