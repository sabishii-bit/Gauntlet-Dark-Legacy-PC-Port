#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr std::string_view kFakeSoundtrack = "fake";

/** A track of another soundtrack: one endless tone. */
class ToneTrack final : public StreamSource {
public:
    AudioStreamDesc desc() const override { return {.sampleRate = 48000, .channels = 2}; }
    bool read(std::vector<f32>& out, usize frames) override {
        out.insert(out.end(), frames * 2, 0.25f);
        return true;
    }
    void rewind() override {}
};

/** Soundtracks of the test's own: `fake`, installed, has a track for every level but
 * `without`; `absent` is not installed. Every track asked for is kept. */
class FakeSoundtracks final : public LevelSoundtracks {
public:
    std::vector<SoundtrackOffer> offers(std::string_view level) override {
        return {
            {.id = std::string{kFakeSoundtrack},
             .label = "soundtrack.fake",
             .installed = true,
             .hasTrack = level != without},
            {.id = "absent", .label = "soundtrack.absent", .installed = false, .hasTrack = true}};
    }
    std::shared_ptr<StreamSource> open(std::string_view id, std::string_view level) override {
        asked.emplace_back(id, level);
        if (id != kFakeSoundtrack || level == without) {
            return nullptr;
        }
        return std::make_shared<ToneTrack>();
    }
    std::vector<SoundtrackOffer> titleOffers() override { return {}; }
    std::shared_ptr<StreamSource> openTitle(std::string_view /*id*/) override { return nullptr; }
    SelectionMusic openSelection(std::string_view /*id*/) override { return {}; }

    std::vector<std::pair<std::string, std::string>> asked;
    std::string without; ///< the level `fake` has no track for
};

/** A level of the game's own data opened with sound, its music the settings' soundtrack. Skips
 * without the game data. */
struct SoundScene {
    static constexpr f64 kStep = 1.0 / 60;

    std::filesystem::path root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    GameConfig config;
    LevelCatalog catalog;
    LevelWorld world;
    GameServices context;
    AudioMixer mixer{48000};
    SoundPlayer sounds{mixer};
    AssetLocator assets{root};
    FakeSoundtracks tracks; ///< outlives the scene that asks it
    PlayScene scene;

    explicit SoundScene(std::string_view chosen, bool linked = true,
                        std::string_view without = {}) {
        test::assetOrSkip("STREAMS/TOWN1.ads");
        tracks.without = without;
        REQUIRE(catalog.load(root));
        const auto level = catalog.byName("G1");
        REQUIRE(level);
        REQUIRE(world.load(device, root, *level));
        choose(chosen);
        context.config = &config;
        context.levels = &catalog;
        context.unpackedRoot = root;
        context.sounds = &sounds;
        context.assets = &assets;
        CharacterSave save;
        save.name = "TRACKS";
        save.progress().health = 4000;
        const std::array party{PartyMember{0, save}};
        PlayOptions options;
        options.welcome = false;
        REQUIRE(scene.open(device, context, world, party, options,
                           {.soundtracks = linked ? &tracks : nullptr}));
    }
    ~SoundScene() { scene.close(); }
    SoundScene(const SoundScene&) = delete;
    SoundScene& operator=(const SoundScene&) = delete;
    SoundScene(SoundScene&&) = delete;
    SoundScene& operator=(SoundScene&&) = delete;

    /** Chooses `soundtrack` for Dark Legacy's worlds, as the settings save it. */
    void choose(std::string_view soundtrack) {
        config.audio.soundtracks[std::string(kDarkLegacySoundtrack)] = soundtrack;
    }

    void steps(s32 count) {
        for (s32 i = 0; i < count; ++i) {
            REQUIRE(scene.update(kStep, PlayScene::Inputs{}) == PlayOutcome::Running);
        }
    }
};
} // namespace

TEST_CASE("a level sets every soundtrack's track out beside its music and hears the one the "
          "settings name",
          "[play-scene][soundtrack][assets]") {
    using Asked = std::vector<std::pair<std::string, std::string>>;
    SECTION("Dark Legacy's own is heard, the other's track for the level playing unheard") {
        const SoundScene f(kDarkLegacySoundtrack);
        // By the level's name in the catalogue; one not installed is not asked for.
        CHECK(f.tracks.asked == Asked{{"fake", "G1"}});
        CHECK(f.scene.soundscape().soundtrackHeard().empty());
        CHECK(f.sounds.isPlaying(f.scene.music()));
    }
    SECTION("another's is heard from the level's start") {
        const SoundScene f(kFakeSoundtrack);
        CHECK(f.tracks.asked == Asked{{"fake", "G1"}});
        CHECK(f.scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
        CHECK(f.sounds.isPlaying(f.scene.music()));
    }
    SECTION("one with no track for the level leaves it its own") {
        SoundScene f(kFakeSoundtrack, true, "G1");
        CHECK(f.tracks.asked.empty());
        CHECK(f.scene.soundscape().soundtrackHeard().empty());
        f.scene.followSoundtrackSetting();
        CHECK(f.scene.soundscape().soundtrackHeard().empty());
        CHECK(f.sounds.isPlaying(f.scene.music()));
    }
    SECTION("with no soundtracks linked the setting is kept and Dark Legacy's is heard") {
        const SoundScene f(kFakeSoundtrack, false);
        CHECK(f.scene.soundscape().soundtrackHeard().empty());
        CHECK(f.sounds.isPlaying(f.scene.music()));
        CHECK(f.config.audio.soundtrackFor(kDarkLegacySoundtrack) == kFakeSoundtrack);
    }
}

TEST_CASE("a soundtrack chosen while the level stands still is heard at once, and one changed in "
          "play at the next step, with nothing started again",
          "[play-scene][soundtrack][assets]") {
    SoundScene f(kDarkLegacySoundtrack);
    f.steps(5);
    const SoundHandle own = f.scene.music();
    REQUIRE(f.sounds.isPlaying(own));
    const usize voices = f.sounds.voiceCount();
    const usize asks = f.tracks.asked.size();
    // The pause menu saves a choice while nothing steps: the scene is told and the other is
    // heard, the level's own stream playing on under it.
    f.choose(kFakeSoundtrack);
    f.scene.followSoundtrackSetting();
    CHECK(f.scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
    CHECK(f.scene.music() == own);
    CHECK(f.sounds.isPlaying(own));
    CHECK(f.sounds.voiceCount() == voices);
    // No track is opened for it: the one opened with the level is as far along as the level.
    CHECK(f.tracks.asked.size() == asks);
    f.scene.followSoundtrackSetting();
    f.steps(3);
    CHECK(f.tracks.asked.size() == asks);
    CHECK(f.scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
    // A change the scene is not told of is taken as it next steps.
    f.choose(kDarkLegacySoundtrack);
    CHECK(f.scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
    f.steps(1);
    CHECK(f.scene.soundscape().soundtrackHeard().empty());
    CHECK(f.scene.music() == own);
    CHECK(f.sounds.isPlaying(own));
    CHECK(f.tracks.asked.size() == asks);
}

TEST_CASE("machines hearing different soundtracks agree on every digest",
          "[play-scene][soundtrack][native-state-digest][assets]") {
    auto own = std::make_unique<SoundScene>(kDarkLegacySoundtrack);
    auto other = std::make_unique<SoundScene>(kFakeSoundtrack);
    REQUIRE(other->scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
    const auto digests = [&] {
        const auto left = own->scene.nativeAgreementDigest();
        const auto right = other->scene.nativeAgreementDigest();
        REQUIRE(left);
        REQUIRE(right);
        return std::pair{*left, *right};
    };
    {
        const auto [left, right] = digests();
        CHECK(left == right);
    }
    for (s32 tick = 0; tick < 240; ++tick) {
        own->steps(1);
        other->steps(1);
        // One goes back to Dark Legacy's and over again on the way: nothing the game counts moves.
        if (tick == 80) {
            other->choose(kDarkLegacySoundtrack);
        }
        if (tick == 160) {
            other->choose(kFakeSoundtrack);
            other->scene.followSoundtrackSetting();
        }
        if (tick % 40 == 0) {
            CAPTURE(tick);
            const auto [left, right] = digests();
            REQUIRE(left == right);
        }
    }
    CHECK(other->scene.soundscape().soundtrackHeard() == kFakeSoundtrack);
    CHECK(own->scene.soundscape().soundtrackHeard().empty());
}
