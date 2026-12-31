#include "game/scenes/StepFixture.h"

#include <algorithm>
#include <filesystem>
#include <format>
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
#include "game/config/GameConfig.h"
#include "game/console/SpawnRequest.h"
#include "game/enemies/Enemies.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace gdl::test {
namespace {

constexpr u64 kEpoch = 1;
constexpr s32 kMostTicksOffline = 4;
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

StepFixture::StepFixture(const std::filesystem::path& root, const Options& options)
    : m_play(options.play), m_config(options.config.value_or(game::GameConfig{})),
      m_party(options.party.value_or(partyOf(options.seats))), m_links(options.links) {
    m_config.timing.tickRate = options.tickRate;
    REQUIRE(m_strings.load(dataDirectory() / "text", "en"));
    REQUIRE(m_world.load(m_device, root, stageNamed(root, options.stage)));
    m_services.config = &m_config;
    m_services.strings = &m_strings;
    m_services.unpackedRoot = root;
    if (options.silentMechanic) {
        REQUIRE(m_mechanics.add(FakeMechanic::descriptor(kSilentMechanic)));
        m_config.game.mechanics[std::string(kSilentMechanic)] = true;
        m_services.mechanics = &m_mechanics;
    }
    m_links.stopTimeTotal = &m_stopTimeTotal;
    reopen();
}

void StepFixture::reopen() {
    game::PlayOptions play;
    play.welcome = false;
    REQUIRE(m_scene.open(m_device, m_services, m_world, m_party, play, m_links));
}

game::LevelRef StepFixture::stageNamed(const std::filesystem::path& root, std::string_view name) {
    if (!m_levels.load(root)) {
        return SyntheticStageBuilder::levelRef(name);
    }
    m_services.levels = &m_levels;
    auto stage = m_levels.byName(name);
    REQUIRE(stage);
    return *std::move(stage);
}

std::vector<std::string> StepFixture::play() {
    return play(Turn{});
}

std::vector<std::string> StepFixture::play(const Turn& turn) {
    auto step = m_play == FixturePlay::Offline ? stepOffline(turn) : stepShared(turn);
    REQUIRE(step.outcome == game::PlayOutcome::Running);
    m_reports = std::move(step.placementReports);
    std::vector<std::string> replies;
    replies.reserve(step.replies.size());
    for (const auto& reply : step.replies) {
        replies.push_back(reply.text);
    }
    return replies;
}

game::PlayScene::LocalStep StepFixture::stepShared(const Turn& turn) {
    REQUIRE(turn.ticks == 1);
    const u64 coming = m_tick + 1;
    REQUIRE(m_history.capture(coming, [this](auto& saved) { return m_scene.saveLocal(saved); }));
    m_tick = coming;
    auto step = m_scene.recordStep(kEpoch, m_tick, secondsOf(turn), turn.inputs, turn.lines);
    return {step.outcome, std::move(step.consoleReplies), std::move(step.placementReports)};
}

game::PlayScene::LocalStep StepFixture::stepOffline(const Turn& turn) {
    REQUIRE(turn.ticks >= 1);
    REQUIRE(turn.ticks <= kMostTicksOffline);
    m_tick += static_cast<u64>(turn.ticks);
    return m_scene.step(secondsOf(turn), turn.inputs, turn.lines);
}

f64 StepFixture::secondsOf(const Turn& turn) const {
    return static_cast<f64>(turn.ticks) / m_config.timing.tickRate;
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

s32 StepFixture::freeSlots() const {
    const game::Enemies& enemies = m_scene.enemies();
    return enemies.most() - static_cast<s32>(enemies.count());
}

s32 StepFixture::fillPool(s32 free) {
    s32 added = 0;
    for (s32 room = freeSlots() - free; room > 0; room = freeSlots() - free) {
        const auto before = static_cast<s32>(m_scene.enemies().count());
        say(std::format("spawn enemy gru 1 {}", std::min(room, game::SpawnRequest::kMostSpawned)));
        const s32 stood = static_cast<s32>(m_scene.enemies().count()) - before;
        if (stood <= 0) {
            break;
        }
        added += stood;
    }
    return added;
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
