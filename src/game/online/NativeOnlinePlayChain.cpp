#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/online/NativeOnlinePlayData.h"

namespace gdl::game {

void NativeOnlinePlay::Data::Level::shelve() {
    auto& active = chain.active;
    const auto ticks = driver.journal().through();
    if (!chain.replayable || !active.terminal || ticks == 0 || active.terminal->tick != ticks ||
        driver.journal().epoch() != active.context.epoch ||
        active.periods.size() != ticks / NativeRollbackDriver::kDigestPeriod ||
        ticks > EpochInputJournal::kMaxFrames - chain.retained) {
        chain = {};
        chain.replayable = false;
        return;
    }
    active.journal = driver.retireJournal();
    active.delta = std::move(resumed);
    chain.retained += ticks;
    chain.previous.push_back(std::move(active));
}

const NativeOnlinePlay::Data::StageChainMemento::Segment*
NativeOnlinePlay::Data::CatchUpState::previous() const {
    const auto& prior = candidate->chain.previous;
    return segment < prior.size() ? &prior[segment] : nullptr;
}

bool NativeOnlinePlay::Data::CatchUpState::beginPrevious(u8 localPeer) {
    const auto* prior = previous();
    (void)localPeer;
    if (!prior ||
        (prior->context.transition != MatchTransition::Regroup &&
         !candidate->scene.beginRecordedAudio(prior->context.epoch)) ||
        !candidate->driver.bind(candidate->scene, prior->context, 1,
                                NativeRollbackDriver::AudioMode::Required)) {
        return false;
    }
    for (const auto& drop : prior->drops) {
        if (!candidate->driver.suspend(drop.peer, drop.tick)) {
            return false;
        }
    }
    return candidate->driver.beginRebuild(prior->journal.through());
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::finishPrevious(MatchSession& match) {
    auto& repair = *catchUp;
    auto& candidate = *repair.candidate;
    if (!candidate.driver.finishRebuild()) {
        return fail(Failure::Scene);
    }
    ++repair.segment;
    const auto* next = repair.previous();
    const auto& part = next ? *next : candidate.chain.active;
    const bool changing = part.context.transition == MatchTransition::Regroup;
    if (changing) {
        if (!candidate.changeParty(part.context, part.arrivals)) {
            return fail(Failure::Scene);
        }
    } else {
        candidate.unbind();
        candidate.scene.suspendForChallenge();
        const auto& command = next ? next->delta : candidate.resumed;
        if (!command) {
            return fail(Failure::Scene);
        }
        command->execute(candidate.scene, setup->stopTimeTotal());
    }
    if (next ? !repair.beginPrevious(match.localPeer())
             : !(changing ? candidate.driver.bind(candidate.scene, part.context, match.localPeer(),
                                                  NativeRollbackDriver::AudioMode::Required)
                          : candidate.bindDriver(match)) ||
                   !applyDrops(candidate) || !candidate.driver.beginRebuild(repair.target)) {
        log::error("Native online resync: could not resume segment {}", repair.segment);
        return fail(Failure::Scene);
    }
    return phase;
}

}
