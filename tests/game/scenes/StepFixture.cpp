#include "game/scenes/StepFixture.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeMechanic.h"
#include "TestSupport.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/enemies/Enemies.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace gdl::test {
namespace {

constexpr u64 kEpoch = 1;
constexpr u32 kTickRate = 60;
constexpr s32 kFullHealth = 4000;
constexpr f32 kFullTurbo = 100;
constexpr std::string_view kSilentMechanic = "silent";

std::vector<game::PartyMember> partyOf(s32 seats) {
    std::vector<game::PartyMember> party;
    for (s32 seat = 0; seat < seats; ++seat) {
        game::CharacterSave save;
        save.name = "TESTER";
        save.character = seat;
        save.color = seat;
        save.progress().health = kFullHealth;
        party.push_back({seat, save, static_cast<usize>(seat), false, kFullTurbo});
    }
    return party;
}

} // namespace

StepFixture::StepFixture(const std::filesystem::path& root) : StepFixture(root, Options{}) {}

StepFixture::StepFixture(const std::filesystem::path& root, const Options& options) {
    m_config.timing.tickRate = kTickRate;
    REQUIRE(m_strings.load(dataDirectory() / "text", "en"));
    REQUIRE(m_world.load(m_device, root, SyntheticStageBuilder::levelRef()));
    m_services.config = &m_config;
    m_services.strings = &m_strings;
    m_services.unpackedRoot = root;
    if (options.silentMechanic) {
        REQUIRE(m_mechanics.add(FakeMechanic::descriptor(kSilentMechanic)));
        m_config.game.mechanics[std::string(kSilentMechanic)] = true;
        m_services.mechanics = &m_mechanics;
    }
    game::PlayOptions play;
    play.welcome = false;
    REQUIRE(m_scene.open(m_device, m_services, m_world, partyOf(options.seats), play,
                         {.stopTimeTotal = &m_stopTimeTotal}));
}

std::vector<std::string> StepFixture::play() {
    return play(Turn{});
}

std::vector<std::string> StepFixture::play(const Turn& turn) {
    const u64 coming = m_tick + 1;
    REQUIRE(m_history.capture(coming, [this](auto& saved) { return m_scene.saveLocal(saved); }));
    m_tick = coming;
    const auto step = m_scene.recordStep(kEpoch, m_tick, 1.0 / kTickRate, turn.inputs, turn.lines);
    REQUIRE(step.outcome == game::PlayOutcome::Running);
    std::vector<std::string> replies;
    replies.reserve(step.consoleReplies.size());
    for (const auto& reply : step.consoleReplies) {
        replies.push_back(reply.text);
    }
    return replies;
}

std::string StepFixture::say(std::string line, u8 seat) {
    Turn turn;
    turn.lines.push_back({seat, std::move(line)});
    const auto replies = play(turn);
    REQUIRE(replies.size() == 1);
    return replies.front();
}

void StepFixture::idle(s32 ticks) {
    for (s32 played = 0; played < ticks; ++played) {
        play();
    }
}

void StepFixture::enter() {
    idle(game::PlayScene::kSpawnTicks);
}

bool StepFixture::rewindBefore(u64 tick) {
    const auto* saved = m_history.find(tick);
    if (saved == nullptr || !m_scene.restoreLocal(*saved)) {
        return false;
    }
    m_history.discardAfter(tick);
    m_tick = tick - 1;
    return true;
}

NativeStateDigest::Digest StepFixture::digest() {
    const auto digest = m_scene.nativeAgreementDigest();
    REQUIRE(digest);
    return *digest;
}

NativeStateDigest::Digest StepFixture::digestBefore(std::string_view owner) {
    game::PlayScene::NativeDigestProfile profile;
    REQUIRE(m_scene.nativeAgreementDigest(&profile));
    const auto found = std::ranges::find(profile.samples, owner,
                                         &game::PlayScene::NativeDigestProfile::Sample::owner);
    REQUIRE(found != profile.samples.end());
    REQUIRE(found != profile.samples.begin());
    const auto& digest = std::prev(found)->runningDigest;
    REQUIRE(digest);
    return *digest;
}

std::vector<StepFixture::Body> StepFixture::bodies() const {
    const game::Enemies& enemies = m_scene.enemies();
    std::vector<Body> bodies;
    for (s32 id = 0; id < enemies.most(); ++id) {
        if (!enemies.alive(id)) {
            continue;
        }
        const auto shown = enemies.presentation(id);
        const auto observed = enemies.observe(id);
        REQUIRE(shown);
        REQUIRE(observed);
        bodies.push_back({shown->kind, shown->tier, shown->position, observed->health});
    }
    return bodies;
}

} // namespace gdl::test
