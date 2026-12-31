#include <array>
#include <filesystem>
#include <format>
#include <string_view>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "NativeStateSupport.h"
#include "TestSupport.h"
#include "fixtures/NativeSoundBank.h"
#include "game/audio/LevelSoundscape.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr std::string_view kLine = "S_LENT_LINE";
constexpr s16 kLevelTone = 8192;

void writeBank(const std::filesystem::path& directory, std::string_view line,
               s16 sample = kLevelTone) {
    const std::array<test::NativeSoundSample, 1> samples{
        {{48000, {sample, sample, sample, sample}}}};
    test::writeNativeSoundBank(directory,
                               std::format(R"({{"sounds":[{{"index":0,"name":"{}",
        "id":0,"duration":-1,"volume":127,"duck":0,"priority":0,
        "sequence":[{{"sample":0,"loopStart":true,"loopBack":true}}]}}]}})",
                                           line),
                               samples);
}

struct Stage {
    std::filesystem::path root;
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    LevelSoundscape sounds;

    explicit Stage(std::filesystem::path where) : root(std::move(where)) {
        sounds.open(root, &player, nullptr);
    }
    std::filesystem::path bank(std::string_view name) const { return root / "audio" / name; }
    f32 heard() {
        std::array<f32, 128> output{};
        mixer.mix(output);
        return output.back();
    }
};

TEST_CASE("a bank loaded ahead is silent until a line uses it",
          "[game][soundscape][soundscape-warm]") {
    const auto root = test::scratchDirectory("soundscape-warm");
    writeBank(root / "audio/LENT", kLine);
    Stage warmed(root);
    Stage plain(root);
    const auto untouched = test::liveDigest(plain.sounds);
    LevelSoundscape::LocalSnapshot before;
    warmed.sounds.saveLocal(before);

    REQUIRE(warmed.sounds.warmBank(warmed.bank("LENT")));
    REQUIRE(warmed.sounds.warmBank(warmed.bank("LENT")));
    CHECK_FALSE(warmed.sounds.hasNamed(kLine));
    CHECK(warmed.sounds.playNamed(kLine) == kNoSound);
    CHECK(warmed.sounds.lengthOf(kLine) == 0);
    CHECK(warmed.heard() == 0);
    CHECK(test::liveDigest(warmed.sounds) == untouched);
    LevelSoundscape::LocalSnapshot after;
    warmed.sounds.saveLocal(after);
    CHECK(warmed.sounds.equalLocal(before, after));

    REQUIRE(warmed.sounds.borrowBank(warmed.bank("LENT")));
    REQUIRE(plain.sounds.borrowBank(plain.bank("LENT")));
    CHECK(warmed.sounds.hasNamed(kLine));
    CHECK(test::liveDigest(warmed.sounds) == test::liveDigest(plain.sounds));
    CHECK(test::liveDigest(warmed.sounds) != untouched);
    REQUIRE(warmed.sounds.playNamed(kLine) != kNoSound);
    CHECK(warmed.heard() > 0);

    REQUIRE(warmed.sounds.restoreLocal(before));
    CHECK(test::liveDigest(warmed.sounds) == untouched);
    CHECK_FALSE(warmed.sounds.hasNamed(kLine));
}

TEST_CASE("a line uses the bank loaded ahead without its files, until the stage closes",
          "[game][soundscape][soundscape-warm]") {
    const auto root = test::scratchDirectory("soundscape-warm-files");
    writeBank(root / "audio/LENT", kLine);
    Stage stage(root);
    REQUIRE(stage.sounds.warmBank(stage.bank("LENT")));
    std::filesystem::remove_all(root / "audio");
    CHECK(stage.sounds.warmBank(stage.bank("LENT")));
    REQUIRE(stage.sounds.borrowBank(stage.bank("LENT")));
    CHECK(stage.sounds.hasNamed(kLine));

    stage.sounds.close();
    stage.sounds.open(root, &stage.player, nullptr);
    CHECK_FALSE(stage.sounds.warmBank(stage.bank("LENT")));
    CHECK_FALSE(stage.sounds.borrowBank(stage.bank("LENT")));
    CHECK_FALSE(stage.sounds.hasNamed(kLine));
}

TEST_CASE("the order of loading ahead does not decide which bank a shared name is heard from",
          "[game][soundscape][soundscape-warm]") {
    const auto root = test::scratchDirectory("soundscape-warm-order");
    writeBank(root / "audio/HIGH", kLine, kLevelTone);
    writeBank(root / "audio/DEEP", kLine, -kLevelTone);
    Stage stage(root);
    REQUIRE(stage.sounds.warmBank(stage.bank("DEEP")));
    REQUIRE(stage.sounds.warmBank(stage.bank("HIGH")));
    REQUIRE(stage.sounds.borrowBank(stage.bank("HIGH")));
    REQUIRE(stage.sounds.borrowBank(stage.bank("DEEP")));
    REQUIRE(stage.sounds.playNamed(kLine) != kNoSound);
    CHECK(stage.heard() > 0);
}

TEST_CASE("loading ahead beside a bank in use changes neither what is heard nor what was saved",
          "[game][soundscape][soundscape-warm][soundscape-local-rewind]") {
    const auto root = test::scratchDirectory("soundscape-warm-beside");
    writeBank(root / "audio/USED", kLine);
    writeBank(root / "audio/LENT", "S_OTHER_LINE");
    Stage stage(root);
    REQUIRE(stage.sounds.borrowBank(stage.bank("USED")));
    const auto used = test::liveDigest(stage.sounds);
    LevelSoundscape::LocalSnapshot saved;
    stage.sounds.saveLocal(saved);
    const SoundHandle voice = stage.sounds.playNamed(kLine);
    REQUIRE(stage.sounds.isPlaying(voice));

    REQUIRE(stage.sounds.warmBank(stage.bank("LENT")));
    REQUIRE(stage.sounds.warmBank(stage.bank("USED")));
    CHECK(test::liveDigest(stage.sounds) == used);
    CHECK(stage.sounds.isPlaying(voice));
    CHECK(stage.heard() > 0);
    CHECK_FALSE(stage.sounds.hasNamed("S_OTHER_LINE"));
    REQUIRE(stage.sounds.restoreLocal(saved));
    CHECK(test::liveDigest(stage.sounds) == used);
    CHECK(stage.sounds.hasNamed(kLine));
}

TEST_CASE("a bank that is missing or damaged is not loaded ahead, and is asked for again",
          "[game][soundscape][soundscape-warm]") {
    const bool damaged = GENERATE(false, true);
    CAPTURE(damaged);
    const auto root = test::scratchDirectory("soundscape-warm-damaged");
    std::filesystem::create_directories(root / "audio");
    if (damaged) {
        writeBank(root / "audio/LENT", kLine);
        writeTextFile(root / "audio/LENT.VBK", "invalid native bank");
    }
    Stage stage(root);
    const auto untouched = test::liveDigest(stage.sounds);
    CHECK_FALSE(stage.sounds.warmBank(stage.bank("LENT")));
    CHECK_FALSE(stage.sounds.borrowBank(stage.bank("LENT")));
    CHECK(test::liveDigest(stage.sounds) == untouched);

    writeBank(root / "audio/LENT", kLine);
    REQUIRE(stage.sounds.warmBank(stage.bank("LENT")));
    CHECK(test::liveDigest(stage.sounds) == untouched);
    CHECK(stage.sounds.borrowBank(stage.bank("LENT")));
}

TEST_CASE("a bank of the same name in another folder is neither loaded ahead nor used",
          "[game][soundscape][soundscape-warm]") {
    const auto root = test::scratchDirectory("soundscape-warm-folder");
    writeBank(root / "audio/LENT", kLine);
    writeBank(root / "other/LENT", "S_OTHER_LINE");
    Stage stage(root);
    REQUIRE(stage.sounds.warmBank(stage.bank("LENT")));
    CHECK_FALSE(stage.sounds.warmBank(root / "other/LENT"));
    CHECK_FALSE(stage.sounds.borrowBank(root / "other/LENT"));
    CHECK_FALSE(stage.sounds.hasNamed("S_OTHER_LINE"));
    REQUIRE(stage.sounds.borrowBank(stage.bank("LENT")));
    CHECK(stage.sounds.hasNamed(kLine));
}

} // namespace
