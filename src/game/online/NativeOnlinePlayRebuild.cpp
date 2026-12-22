#include <algorithm>

#include "engine/core/Types.h"

#include "game/netplay/OnlineSession.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/rollback/InputJournal.h"

namespace gdl::game {

std::vector<InputCommand> NativeOnlinePlay::Data::heldInputs(u64 through) const {
    const auto& match = session->match();
    const auto drops = match.dropsFor(match.context().epoch);
    auto held = level->driver.actualInputsAfter(through);
    std::erase_if(held, [&](const InputCommand& command) {
        return std::ranges::any_of(drops, [&](const MatchSession::Drop& drop) {
            return match.context().owners[command.seat] == drop.peer && command.tick >= drop.tick;
        });
    });
    return held;
}

bool NativeOnlinePlay::Data::serveJournal(MatchSession& match,
                                          const MatchSession::Resync& pending) {
    return level && stream.serve(match, pending, level->driver, MatchSession::Clock::now());
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::rebuild(MatchSession& match) {
    const auto target = match.resyncRequested();
    if (!current || !target || *target == 0 || *target % NativeRollbackDriver::kDigestPeriod != 0 ||
        match.repairJournal().through() > *target ||
        (match.journalReady() && match.repairJournal().through() != *target)) {
        return fail(Failure::Scene);
    }
    phase = Phase::Resyncing;
    if (!catchUp) {
        quiet();
        if (match.repairJournal().through() == 0) {
            return phase;
        }
        return startRepair(match, *target);
    }
    if (!catchUp->candidate || catchUp->target != *target) {
        return fail(Failure::Scene);
    }
    switch (catchUp->state) {
    case CatchUpState::State::Replaying: return replayRepair(match);
    case CatchUpState::State::Verifying: return match.journalReady() ? finishRepair(match) : phase;
    default: return fail(Failure::Scene);
    }
}

}
