#include <utility>
#include <variant>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/party/PlayInput.h"
#include "game/scenes/ClassUnlocks.h"

namespace gdl::game {

u64 NativeOnlinePlay::Data::agreedTick() const {
    const auto& match = session->match();
    const auto* agreement = match.nativeAgreement();
    return agreement != nullptr && match.context().epoch == epoch ? agreement->agreedTick() : 0;
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::updateFrame(const SessionInputs::Frame& devices,
                                                            bool read) {
    if (session == nullptr || phase == Phase::Failed) {
        return phase;
    }
    if (level) {
        level->scene.settlePresentation();
        towerShop.settleLook();
    }
    advanced = false;
    auto localDevices = devices;
    for (usize index = 0; index < localDevices.size(); ++index) {
        const u32 bit = 1U << index;
        if (read && (releasingDevices & bit) != 0 && buttonsUp(devices[index])) {
            releasingDevices &= ~bit;
        }
        if (consoleCaptured ||
            ((pausedDevices | releasingDevices | towerShop.devices()) & bit) != 0) {
            localDevices[index] = {};
        }
    }
    session->update(1.0 / 60);
    auto& match = session->match();
    if (session->phase() != OnlineSession::Phase::Active ||
        match.phase() == MatchSession::Phase::Stopped || !match.nativeInputs()) {
        return fail(Failure::Session);
    }
    if (phase == Phase::Finished) {
        return phase;
    }
    if (boundary && boundary->deferred) {
        return prepareBoundary() ? phase : fail(Failure::Session);
    }
    if (boundary && match.pendingNativeContext()) {
        if (!boundary->matches(*match.pendingNativeContext()) ||
            !match.completeNativeBoundary(boundary->sourceEpoch, boundary->sourceTick)) {
            return fail(Failure::Scene);
        }
    }
    if (match.phase() == MatchSession::Phase::Loading && match.context().epoch != epoch) {
        phase = Phase::Loading;
        if (!load(localDevices)) {
            return phase;
        }
    }
    if (match.phase() != MatchSession::Phase::Running) {
        if (level && level->scene.recordedAudioEpoch() != 0) {
            level->scene.serviceRecordedAudio(1.0f / 60);
        }
        return phase;
    }
    if (epoch == 0 || epoch != match.context().epoch) {
        return fail(Failure::Scene);
    }
    if (match.context().transition == MatchTransition::Shop) {
        return updateShop(localDevices);
    }
    if (!level && !catchUp) {
        return fail(Failure::Scene);
    }
    if (boundary && match.pendingNativeContext() &&
        !boundary->matches(*match.pendingNativeContext())) {
        return fail(Failure::Scene);
    }
    for (const auto& drop : match.takeDrops()) {
        auto& target = catchUp ? catchUp->candidate : level;
        if (drop.epoch == epoch && (!catchUp || !catchUp->previous()) &&
            !target->driver.suspend(drop.peer, drop.tick)) {
            return fail(Failure::Input);
        }
    }
    if (const auto pending = match.pendingResync()) {
        if (!serveJournal(match, *pending)) {
            return fail(Failure::Session);
        }
    } else {
        stream.reset();
    }
    if (match.resyncRequested() || catchUp) {
        return rebuild(match);
    }
    const auto local = selection->inputs(*session, localDevices);
    auto console = match.host() && level->driver.sampleReady() && !level->driver.tentativeTerminal()
                       ? match.takeConsoleRequest()
                       : std::nullopt;
    if (!local || !level->driver.sample(*local, std::move(console), pressRegroup())) {
        return fail(Failure::Input);
    }
    if (!match.publishNativeInputs(level->driver.redundantInputs(), level->driver.nextTick()) ||
        !session->flush()) {
        return fail(Failure::Session);
    }
    if (!match.reportHostReceipts(level->driver)) {
        return fail(Failure::Input);
    }
    const auto end = match.nativeEndTick();
    const auto result = level->driver.advance(!end || level->driver.nextTick() <= *end);
    for (const auto& reply : result.consoleReplies) {
        if (selection->device(*session, reply.seat)) {
            if (consoleReplies.size() >= 64) {
                consoleReplies.erase(consoleReplies.begin());
            }
            consoleReplies.push_back(reply.text);
        }
    }
    if (result.status == NativeRollbackDriver::Status::Failed) {
        log::error("Native rollback failed at epoch {} tick {}: {}", epoch,
                   level->driver.nextTick(), static_cast<u32>(level->driver.failure()));
        return fail(Failure::Scene);
    }
    if (!match.publishNativeInputs(level->driver.redundantInputs(), level->driver.nextTick()) ||
        !match.confirmNativeTick(epoch, level->driver.confirmedTick())) {
        return fail(Failure::Session);
    }
    auto& segment = level->chain.active;
    for (const auto& observation : result.digests) {
        if (observation.tick !=
            (segment.periods.size() + 1) * NativeRollbackDriver::kDigestPeriod) {
            return fail(Failure::Scene);
        }
        segment.periods.push_back(observation.digest);
        if (!match.observeNative(observation.tick, observation.digest)) {
            log::error("Native simulation agreement failed at epoch {} tick {}", epoch,
                       observation.tick);
            return fail(Failure::Scene);
        }
    }
    const bool terminalResult = result.status == NativeRollbackDriver::Status::Travel ||
                                result.status == NativeRollbackDriver::Status::Regroup ||
                                result.status == NativeRollbackDriver::Status::GameOver ||
                                result.status == NativeRollbackDriver::Status::Leave;
    if (terminalResult) {
        if (terminal || !result.terminalDigest ||
            result.terminalDigest->tick != level->driver.confirmedTick() ||
            !match.observeNativeTerminal(epoch, result.terminalDigest->tick,
                                         result.terminalDigest->digest, MatchSession::Clock::now(),
                                         result.status == NativeRollbackDriver::Status::Regroup)) {
            return fail(Failure::Scene);
        }
        segment.terminal = result.terminalDigest;
        terminal = ConfirmedTerminal{result.status, result.terminalDigest->tick};
    } else if (result.terminalDigest) {
        return fail(Failure::Scene);
    }
    if (!result.audio) {
        return fail(Failure::Scene);
    }
    towerShop.takeReceipts(result.actions, session->seats());
    for (const auto& action : result.actions) {
        if (!level->scene.dispatchOutput(action)) {
            return fail(Failure::Scene);
        }
        if (level->world.imported()) {
            const auto* reward = std::get_if<PlayScene::UnlockClassesOutput>(&action.event.payload);
            if (reward != nullptr) {
                u16 known = unlocks ? unlocks->unlockedClasses() : 0;
                for (auto& member : selection->localMembers()) {
                    known |= member.save.classUnlock;
                    member.save.classUnlock |= reward->mask;
                }
                const auto fresh = static_cast<u16>(reward->mask & ~known);
                if (unlocks != nullptr && fresh != 0) {
                    unlocks->unlockClasses(fresh);
                }
            }
        }
    }
    keepShopTrades(agreedTick());
    level->scene.dispatchRecordedAudio(*result.audio);
    level->scene.serviceRecordedAudio(1.0f / 60);
    if (end && level->driver.confirmedTick() >= *end &&
        (!terminal || (terminal->outcome != NativeRollbackDriver::Status::Travel &&
                       terminal->outcome != NativeRollbackDriver::Status::Regroup)) &&
        !boundary) {
        return fail(Failure::Scene);
    }
    if (!boundary && !serveFollowers()) {
        return fail(Failure::Session);
    }
    if (terminal && match.nativeTerminalAgreed(epoch, terminal->tick) &&
        terminal->outcome == NativeRollbackDriver::Status::Regroup) {
        keepShopTrades(terminal->tick);
        if (!regroup()) {
            return fail(Failure::Session);
        }
        return phase;
    }
    if (terminal && match.nativeTerminalAgreed(epoch, terminal->tick)) {
        keepShopTrades(terminal->tick);
        saveShopTrades();
        outcome = terminal->outcome;
        terminal.reset();
        if (outcome == NativeRollbackDriver::Status::Travel) {
            travel();
        } else {
            quiet();
            endTowerVisit(true);
            phase = Phase::Finished;
        }
    } else if (!boundary) {
        outcome = terminal ? NativeRollbackDriver::Status::Held : result.status;
        advanced = !terminal && result.status == NativeRollbackDriver::Status::Advanced;
        phase = Phase::Playing;
        entry.close();
    }
    if (phase != Phase::Failed && match.context().epoch != epoch) {
        if (!boundary || !boundary->matches(match.context())) {
            return fail(Failure::Scene);
        }
        phase = Phase::Loading;
    }
    return phase;
}

}
