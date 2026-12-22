#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "game/rollback/StageProbeFixture.h"
#include "game/rollback/StageProbeState.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::stage_probe;
using Status = Driver::Status;

struct FollowScene {
    test::StageProbeFixture fixture;
    f32 stopTime = 0;
    StageOpeningBuilder stages;
    StageProbeState state;

    explicit FollowScene(std::string_view name) : fixture(name) {
        stages.bind(fixture.device, fixture.services, {.stopTimeTotal = &stopTime});
    }
    void start(const Opening& opening, const MatchContext& context) {
        auto& driver = state.driver;
        REQUIRE(stages.build(opening, {}, state.world, state.scene));
        CHECK_FALSE(driver.bindFollower(state.scene, context));
        REQUIRE(state.scene.beginRecordedAudio(context.epoch));
        CHECK_FALSE(driver.bind(state.scene, context, 0, Driver::AudioMode::Required));
        REQUIRE(driver.bindFollower(state.scene, context));
    }
};

void silent(const Driver::Result& result) {
    CHECK(result.frames.empty());
    CHECK(result.actions.empty());
    CHECK(result.unretractable.empty());
    CHECK(result.consoleReplies.empty());
    CHECK_FALSE(result.audio);
}

TEST_CASE("a host regroup survives journal replay and transfers only unplayed edges",
          "[assets][rollback][native-follower][regroup]") {
    auto leader = std::make_unique<FollowScene>("native-regroup-leader");
    auto& state = leader->state;
    auto& host = state.driver;
    const auto& levels = leader->fixture.levels;
    const auto stage = test::ProbeOptionsBuilder::stage(levels, "G1");
    REQUIRE(stage);
    CharacterSave save;
    save.name = "PROBE";
    save.progress().health = 2000;
    std::vector<PartyMember> party{{0, save}};
    PlayOptions play;
    play.welcome = false;
    const auto opening = Opening::capture(*stage, party, play, {}, 0);
    auto context = matchFor(levels, opening, 9);
    context.inputLead = 2;
    state.open(leader->stages, opening, context, false);
    std::vector<Driver::ConfirmedDigest> checks;
    for (u64 tick = 1; tick <= 600 && !state.scene.canRegroup(1); ++tick) {
        REQUIRE(host.sample({}));
        const auto result = host.advance(true);
        REQUIRE(result.status == Status::Advanced);
        checks.insert(checks.end(), result.digests.begin(), result.digests.end());
    }
    REQUIRE(state.scene.canRegroup(1));
    const auto end = host.confirmedTick() + context.inputLead + 1;
    REQUIRE(host.sample({}, {}, true));
    auto result = host.advance(true);
    REQUIRE(result.status == Status::Advanced);
    checks.insert(checks.end(), result.digests.begin(), result.digests.end());
    REQUIRE(host.queueShopOrder(0, {ShopOrder::Kind::Buy, 2}));
    REQUIRE(host.queueShopOrder(0, {ShopOrder::Kind::Sell, 3}));
    SessionInputs::Frame input;
    input[0].attack = true;
    input[0].attackPressed = true;
    REQUIRE(host.sample(input, ConsoleAction{0, "get key 2"}));
    result = host.advance(true);
    REQUIRE(result.status == Status::Advanced);
    checks.insert(checks.end(), result.digests.begin(), result.digests.end());
    REQUIRE(host.sample({}, ConsoleAction{0, "god"}));
    for (usize n = 0; n < Driver::kShopOrders - 2; ++n) {
        REQUIRE(host.queueShopOrder(0, {ShopOrder::Kind::Buy, 1}));
    }
    result = host.advance(true);
    REQUIRE(result.status == Status::Regroup);
    REQUIRE(result.terminalDigest);
    checks.push_back(*result.terminalDigest);
    CHECK(checks.back().tick == end);
    CHECK(host.control().regroupAsked);
    CHECK(host.journal().through() == end);
    REQUIRE(host.journal().frame(end));
    CHECK(host.journal().frame(end)->at(0).pressed(CommandPress::Regroup));
    const auto carry = host.regroupCarry();
    CHECK(carry.epoch == context.epoch);
    CHECK(carry.console.size() == 2);
    CHECK(carry.presses[0].size() == 1);
    REQUIRE(carry.orders[0].size() == Driver::kShopOrders);
    auto observer = std::make_unique<FollowScene>("native-regroup-observer");
    observer->start(opening, context);
    auto& follower = observer->state.driver;
    const auto replay =
        follower.follow(host.journal(), end, 1000, checks, std::chrono::seconds{30});
    REQUIRE(replay.status == Status::Regroup);
    silent(replay);
    CHECK(replay.terminalDigest == result.terminalDigest);
    CHECK(follower.journal().through() == end);
    CHECK(observer->state.live() == checks.back().digest);
    CHECK(follower.regroupCarry().epoch == 0);
    context.inputLead = 0;
    context.sourceEpoch = context.epoch;
    context.sourceTick = end;
    ++context.epoch;
    context.transition = MatchTransition::Regroup;
    host.clear();
    REQUIRE(state.scene.continueRecordedAudio(context.epoch));
    REQUIRE(host.bind(state.scene, context, 1, Driver::AudioMode::Required));
    REQUIRE(host.resumeRegroup(carry));
    CHECK_FALSE(host.resumeRegroup(carry));
    CHECK_FALSE(host.queueShopOrder(0, {ShopOrder::Kind::Buy, 1}));
    REQUIRE(host.queueShopOrder(0, {ShopOrder::Kind::Leave}));
    CHECK_FALSE(host.queueShopOrder(0, {ShopOrder::Kind::Leave}));
    for (u64 tick = 1; tick <= Driver::kShopOrders + 2; ++tick) {
        REQUIRE(host.sample({}));
        REQUIRE(host.advance(true).status == Status::Advanced);
        const auto played = host.journal().frame(tick);
        REQUIRE(played);
        const auto& command = played->at(0);
        CHECK_FALSE(command.pressed(CommandPress::Regroup));
        CHECK(command.pressed(CommandPress::Attack) == (tick == 1));
        CHECK(command.held(CommandHeld::Attack) == (tick == 1));
        if (tick < 3) {
            REQUIRE(command.console);
            CHECK(command.console->line == (tick == 1 ? "get key 2" : "god"));
        } else {
            CHECK_FALSE(command.console);
        }
        if (tick <= Driver::kShopOrders) {
            CHECK(SessionInputs::playInput(command).shopOrder == carry.orders[0].at(tick - 1));
        } else if (tick == Driver::kShopOrders + 1) {
            CHECK(SessionInputs::playInput(command).shopOrder.kind == ShopOrder::Kind::Leave);
        } else {
            CHECK(command.shopOrder == 0);
        }
    }
}

TEST_CASE("A late regroup and guest movement converge at the same confirmed frame",
          "[assets][rollback][native-follower][regroup]") {
    auto leader = std::make_unique<FollowScene>("native-regroup-host");
    auto remote = std::make_unique<FollowScene>("native-regroup-guest");
    const auto& levels = leader->fixture.levels;
    const auto stage = test::ProbeOptionsBuilder::stage(levels, "G1");
    REQUIRE(stage);
    CharacterSave save;
    save.name = "PROBE";
    save.progress().health = 2000;
    std::vector<PartyMember> party{{0, save}};
    save.character = 1;
    save.color = 1;
    party.push_back({1, save});
    PlayOptions play;
    play.welcome = false;
    const auto opening = Opening::capture(*stage, party, play, {}, 0);
    auto context = matchFor(levels, opening, 9);
    context.owners[1] = 2;
    const auto bind = [&](FollowScene& side, StageOpeningBuilder::Seating seating, u8 peer) {
        auto& state = side.state;
        REQUIRE(side.stages.build(opening, seating, state.world, state.scene));
        REQUIRE(state.scene.beginRecordedAudio(context.epoch));
        REQUIRE(state.driver.bind(state.scene, context, peer, Driver::AudioMode::Required));
    };
    bind(*leader, {1, 0}, 1);
    bind(*remote, {2, 1}, 2);
    auto& host = leader->state.driver;
    auto& guest = remote->state.driver;
    const auto exchange = [&] {
        REQUIRE(host.observePeerTick(2, context.epoch, guest.nextTick()) !=
                Driver::Admission::Invalid);
        REQUIRE(guest.observePeerTick(1, context.epoch, host.nextTick()) !=
                Driver::Admission::Invalid);
        REQUIRE(host.submit(2, guest.redundantInputs()) == Driver::Admission::Accepted);
        REQUIRE(guest.submit(1, host.redundantInputs()) == Driver::Admission::Accepted);
    };
    for (u64 tick = 1; tick <= 600; ++tick) {
        REQUIRE(host.sample({}));
        REQUIRE(guest.sample({}));
        exchange();
        REQUIRE(host.advance().status == Status::Advanced);
        REQUIRE(guest.advance().status == Status::Advanced);
        if (leader->state.scene.canRegroup(1)) {
            break;
        }
    }
    REQUIRE(leader->state.scene.canRegroup(1));
    REQUIRE(remote->state.scene.canRegroup(1));
    const auto end = host.confirmedTick() + 1;
    CHECK_FALSE(guest.sample({}, {}, true));
    REQUIRE(host.sample({}, {}, true));
    SessionInputs::Frame input;
    input[0].move = {{1, 0}, 1};
    REQUIRE(guest.sample(input));
    for (auto* side : {&host, &guest}) {
        const auto predicted = side->advance();
        REQUIRE(predicted.status == Status::Advanced);
        CHECK_FALSE(predicted.terminalDigest);
        CHECK(side->confirmedTick() == end - 1);
        CHECK(side->journal().through() == end - 1);
    }
    REQUIRE(host.tentativeTerminal());
    CHECK_FALSE(guest.tentativeTerminal());
    exchange();
    std::optional<Driver::ConfirmedDigest> terminal;
    for (auto* side : {&host, &guest}) {
        REQUIRE(side->mismatchTick() == end);
        const auto corrected = side->advance(false);
        REQUIRE(corrected.status == Status::Regroup);
        REQUIRE(corrected.terminalDigest);
        CHECK(corrected.terminalDigest->tick == end);
        CHECK(side->statistics().corrections == 1);
        CHECK(side->journal().through() == end);
        if (terminal) {
            CHECK(terminal == corrected.terminalDigest);
        }
        terminal = corrected.terminalDigest;
        CHECK_FALSE(side->advance(false).terminalDigest);
    }
    CHECK(leader->state.live() == terminal->digest);
    CHECK(remote->state.live() == terminal->digest);
}

TEST_CASE("Unseated native replay verifies slices up to a confirmed off-period travel",
          "[assets][rollback][native-follower]") {
    auto leader = std::make_unique<FollowScene>("native-follow-leader");
    const auto& levels = leader->fixture.levels;
    const auto stage = test::ProbeOptionsBuilder::stage(levels, "G1");
    REQUIRE(stage);
    CharacterSave save;
    save.name = "PROBE";
    save.progress().health = 2000;
    std::vector<PartyMember> party{{0, save}};
    save.character = 1;
    save.color = 1;
    party.push_back({1, save});
    PlayOptions play;
    play.welcome = false;
    const auto opening = Opening::capture(*stage, party, play, {}, 0);
    auto context = matchFor(levels, opening, 9);
    leader->state.open(leader->stages, opening, context, false);
    auto& host = leader->state.driver;
    constexpr u64 kEnd = 92;
    std::vector<Driver::ConfirmedDigest> checks;
    for (u64 tick = 1; tick <= kEnd; ++tick) {
        SessionInputs::Frame input;
        input[1].move = {{1, 0}, 1};
        input[0].attack = true;
        std::optional<ConsoleAction> console;
        if (tick == 9) {
            console = ConsoleAction{0, "get key 2"};
        } else if (tick == kEnd) {
            console = ConsoleAction{0, "goto tower"};
        }
        REQUIRE(host.sample(input, console, tick == kEnd));
        const auto result = host.advance(true);
        REQUIRE(result.status == (tick == kEnd ? Status::Travel : Status::Advanced));
        for (const auto& digest : result.digests) {
            checks.push_back(digest);
        }
        if (result.terminalDigest) {
            checks.push_back(*result.terminalDigest);
        }
    }
    REQUIRE(checks.size() == 4);
    REQUIRE(checks.back().tick == kEnd);
    auto journal = host.retireJournal();
    CHECK_FALSE(host.journal().opened());
    REQUIRE(journal.through() == kEnd);
    auto observer = std::make_unique<FollowScene>("native-follow-observer");
    context.inputLead = 3;
    observer->start(opening, context);
    auto& driver = observer->state.driver;
    const auto slice = std::chrono::seconds{30};
    CHECK_FALSE(driver.sampleReady());
    CHECK_FALSE(driver.sample({}));
    CHECK_FALSE(driver.beginRebuild(kEnd));
    CHECK_FALSE(driver.adopt(*journal.frame(1)));
    CHECK(driver.advance(true).status == Status::Failed);
    REQUIRE(driver.failure() == Driver::Failure::None);
    REQUIRE(driver.follow(journal, kEnd, 0, checks, slice).status == Status::Held);
    REQUIRE(driver.follow(journal, kEnd, 4, checks, std::chrono::seconds{0}).status ==
            Status::Held);
    REQUIRE(driver.confirmedTick() == 0);
    const auto initial = driver.follow(journal, kEnd, 7, checks, slice);
    REQUIRE(initial.status == Status::Advanced);
    silent(initial);
    CHECK(driver.confirmedTick() == 7);
    const auto partial = driver.follow(journal, kEnd, 100, {}, slice);
    REQUIRE(partial.status == Status::Advanced);
    CHECK(driver.confirmedTick() == 29);
    CHECK(driver.follow(journal, kEnd, 100, {}, slice).status == Status::Held);
    CHECK(driver.confirmedTick() == 29);
    auto result = driver.follow(journal, kEnd, 100, std::span(checks).first(3), slice);
    REQUIRE(result.status == Status::Advanced);
    silent(result);
    REQUIRE(result.digests.size() == 3);
    CHECK(driver.confirmedTick() == 91);
    result = driver.follow(journal, kEnd, 100, checks, slice);
    REQUIRE(result.status == Status::Travel);
    silent(result);
    REQUIRE(result.terminalDigest);
    CHECK(*result.terminalDigest == checks.back());
    CHECK(driver.confirmedTick() == kEnd);
    CHECK(driver.journal().through() == kEnd);
    CHECK(observer->state.live() == checks.back().digest);
    CHECK(driver.statistics().corrections == 0);
    CHECK(driver.statistics().nativeTicks == kEnd);
    CHECK(driver.redundantInputs().empty());
    const auto again = driver.follow(journal, kEnd, 100, checks, slice);
    CHECK(again.status == Status::Held);
    CHECK_FALSE(again.terminalDigest);
    CHECK(driver.failure() == Driver::Failure::None);

    observer.reset();
    auto mismatch = std::make_unique<FollowScene>("native-follow-mismatch");
    mismatch->start(opening, context);
    auto& rejected = mismatch->state.driver;
    checks[0].digest[0] ^= 1;
    const auto wrong = rejected.follow(journal, kEnd, 100, checks, slice);
    CHECK(wrong.status == Status::Failed);
    silent(wrong);
    CHECK(rejected.failure() == Driver::Failure::Observation);
    CHECK(rejected.confirmedTick() == 29);
    checks[0].digest[0] ^= 1;
    CHECK(rejected.follow(journal, kEnd, 100, checks, slice).status == Status::Failed);
    CHECK(rejected.confirmedTick() == 29);
}
}
