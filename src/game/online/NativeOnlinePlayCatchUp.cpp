#include <algorithm>
#include <chrono>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/OnlineSession.h"
#include "game/online/NativeOnlinePlayData.h"

namespace gdl::game {
namespace {
constexpr auto kRepairSlice = std::chrono::milliseconds{13};
constexpr u64 kMaxTicksPerSlice = 120;
constexpr u64 kDigestPeriod = NativeRollbackDriver::kDigestPeriod;
}

bool NativeOnlinePlay::Data::CatchUpState::adopt(const EpochInputJournal& journal, u64 tick) {
    const auto frame = journal.frame(tick);
    if (!frame) {
        return false;
    }
    for (usize seat = 0; seat < journal.owners().size(); ++seat) {
        if (journal.owners()[seat] != 0 &&
            !candidate->driver.adopt(std::span{&(*frame)[seat], 1})) {
            return false;
        }
    }
    return true;
}

bool NativeOnlinePlay::Data::CatchUpState::verify(u64 tick,
                                                  const NativeStateDigest::Digest& expected) {
    const auto& driver = candidate->driver;
    const auto digest = candidate->scene.nativeAgreementDigest();
    if (!digest || driver.confirmedTick() != tick ||
        NativeRollbackDriver::agreementDigest(*digest, driver.control()) != expected) {
        log::error("Native online resync: rebuilt state disagrees at tick {} of {}", tick, target);
        return false;
    }
    return true;
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::startRepair(MatchSession& match, u64 through) {
    if (!level || through == 0 || through % kDigestPeriod != 0 ||
        through / kDigestPeriod > level->chain.active.periods.size()) {
        return fail(Failure::Scene);
    }
    towerShop.visits().forgetUnsettled();
    auto& repair = catchUp.emplace(CatchUpState{});
    repair.target = through;
    repair.orders = level->driver.takeQueuedShopOrders();
    log::info("Native resync state: epoch={} peer={} prior_next={} prior_confirmed={} "
              "prior_sample={} through={}",
              epoch, match.localPeer(), level->driver.nextTick(), level->driver.confirmedTick(),
              level->driver.sampleTick(), through);
    const bool inPlace = !level->chain.replayable;
    if (inPlace) {
        repair.held = heldInputs(through);
        if (!level->driver.restoreBinding()) {
            log::error("Native online resync: the resumed stage could not return to its start");
            return fail(Failure::Scene);
        }
        level->unbind();
        repair.candidate = std::move(level);
    } else {
        auto& fresh = repair.candidate;
        fresh = std::make_unique<Level>();
        fresh->opening = level->opening;
        fresh->resumed = level->resumed;
        fresh->chain = std::move(level->chain);
        if (!stages.build(fresh->opening, StageOpeningBuilder::Seating::of(session->seats()),
                          fresh->world, fresh->scene)) {
            return fail(Failure::Assets);
        }
    }
    auto& candidate = *repair.candidate;
    candidate.chain.active.periods.resize(through / kDigestPeriod - 1);
    candidate.chain.active.terminal.reset();
    candidate.scene.holdMusic(true);
    if (!candidate.scene.nativePresentationReady() ||
        (repair.previous()
             ? !repair.beginPrevious(match.localPeer())
             : !(inPlace ? candidate.rebindDriver(match) : candidate.bindDriver(match)) ||
                   !applyDrops(candidate) || !candidate.driver.beginRebuild(through))) {
        log::error("Native online resync: the stage could not restart at epoch {}", epoch);
        return fail(Failure::Scene);
    }
    repair.state = CatchUpState::State::Replaying;
    return phase;
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::replayRepair(MatchSession& match) {
    auto& repair = *catchUp;
    auto& candidate = *repair.candidate;
    const auto* previous = repair.previous();
    const auto& journal = previous ? previous->journal : match.repairJournal();
    const auto& periods = previous ? previous->periods : candidate.chain.active.periods;
    const auto deadline = CatchUpState::Clock::now() + kRepairSlice;
    const auto through =
        std::min(journal.through(), candidate.driver.nextTick() + kMaxTicksPerSlice - 1);
    while (candidate.driver.nextTick() <= through) {
        const auto tick = candidate.driver.nextTick();
        if (!repair.adopt(journal, tick)) {
            log::error("Native online resync: invalid inputs at tick {}", tick);
            return fail(Failure::Input);
        }
        const auto replayed = candidate.driver.advance(true);
        if (previous && tick == journal.through()) {
            if ((replayed.status != NativeRollbackDriver::Status::Travel &&
                 replayed.status != NativeRollbackDriver::Status::Regroup) ||
                replayed.terminalDigest != previous->terminal ||
                candidate.driver.confirmedTick() != tick) {
                log::error("Native online resync: parent terminal disagrees at epoch {} tick {}",
                           journal.epoch(), tick);
                return fail(Failure::Scene);
            }
            return finishPrevious(match);
        }
        if (replayed.status != NativeRollbackDriver::Status::Advanced ||
            candidate.driver.confirmedTick() != tick) {
            log::error("Native online resync: replay stopped at tick {} (status {}, failure {})",
                       tick, static_cast<u32>(replayed.status),
                       static_cast<u32>(candidate.driver.failure()));
            return fail(Failure::Scene);
        }
        if (!previous) {
            towerShop.takeReceipts(replayed.actions, session->seats());
        }
        if (!previous && tick == repair.target) {
            repair.state = CatchUpState::State::Verifying;
            break;
        }
        if (tick % kDigestPeriod == 0 &&
            !repair.verify(tick, periods.at(tick / kDigestPeriod - 1))) {
            return fail(Failure::Scene);
        }
        if (CatchUpState::Clock::now() >= deadline) {
            break;
        }
    }
    return phase;
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::finishRepair(MatchSession& match) {
    auto& repair = *catchUp;
    const auto digest = match.resyncDigest();
    if (!digest || !repair.verify(repair.target, *digest)) {
        return fail(Failure::Scene);
    }
    auto& candidate = *repair.candidate;
    candidate.chain.active.periods.push_back(*digest);
    if (level) {
        repair.held = heldInputs(repair.target);
        level->unbind();
    }
    const auto tail = match.repairTail();
    if ((!tail.empty() && !candidate.driver.adopt(tail)) ||
        (!repair.held.empty() && !candidate.driver.adopt(repair.held)) ||
        !candidate.driver.finishRebuild()) {
        log::error("Native online resync: could not resume sampling at tick {} (held {}, tail {})",
                   candidate.driver.nextTick(), repair.held.size(), tail.size());
        return fail(Failure::Scene);
    }
    TowerShop::requeue(candidate.driver, repair.orders);
    if (!candidate.attach(match)) {
        log::error("Native online resync: the rebuilt scene could not attach to the room");
        return fail(Failure::Scene);
    }
    level = std::move(repair.candidate);
    terminal.reset();
    outcome = NativeRollbackDriver::Status::Held;
    if (!match.finishResync()) {
        return fail(Failure::Session);
    }
    repair.state = CatchUpState::State::Live;
    level->scene.holdMusic(false);
    towerShop.holdMusic(level->scene);
    log::info("Native online resync: {} rebuilt to tick {} (epoch {}, peer {})", current->name,
              repair.target, epoch, match.localPeer());
    log::info("Native resync resumed: next={} confirmed={} sample={} rebuild_ms={:.1f}",
              level->driver.nextTick(), level->driver.confirmedTick(), level->driver.sampleTick(),
              std::chrono::duration<f64, std::milli>(CatchUpState::Clock::now() - repair.started)
                  .count());
    catchUp.reset();
    return phase = Phase::Playing;
}

}
