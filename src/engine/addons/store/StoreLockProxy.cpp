#include "engine/addons/store/StoreLockProxy.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

AddonCode codeOf(FileLockOutcome outcome) {
    switch (outcome) {
    case FileLockOutcome::Held: return AddonCode::StoreBusy;
    case FileLockOutcome::Moved: return AddonCode::StoreLockMoved;
    case FileLockOutcome::Link: return AddonCode::StoreLink;
    case FileLockOutcome::CannotLock: return AddonCode::StoreNoLock;
    case FileLockOutcome::Taken:
    case FileLockOutcome::NotAFile:
    case FileLockOutcome::CannotOpen: break;
    }
    return AddonCode::StoreUnwritable;
}

bool mayPass(const StoreLockAttempt& attempt, RefusalPatience deniedPatience) {
    if (attempt.outcome == FileLockOutcome::CannotOpen) {
        return deniedPatience == RefusalPatience::TriesAgain && attempt.refusal.has_value() &&
               attempt.refusal->meaning() == RefusalMeaning::Denied;
    }
    return attempt.outcome == FileLockOutcome::Held || attempt.outcome == FileLockOutcome::Moved;
}

bool isTheSystemsRefusal(FileLockOutcome outcome) {
    return outcome == FileLockOutcome::CannotOpen || outcome == FileLockOutcome::CannotLock;
}

StoreLockTaking takingOf(StoreLockAttempt attempt) {
    if (attempt.lock != nullptr) {
        return {.lock = std::make_unique<StoreLockProxy>(std::move(attempt.lock))};
    }
    return {.lock = nullptr,
            .code = codeOf(attempt.outcome),
            .refusal = isTheSystemsRefusal(attempt.outcome) ? attempt.refusal : std::nullopt};
}

} // namespace

StoreLockTaking StoreLockProxy::take(const StoreFolderFacade& folder, StoreClock& clock,
                                     const StoreLockRequest& request) {
    const std::chrono::milliseconds end = clock.now() + StoreLimits::kLongestLockWait;
    StoreLockAttempt attempt = folder.tryLock();
    const auto triesAgainAfter = [&](std::chrono::milliseconds pause) {
        if (!mayPass(attempt, request.deniedPatience) || clock.wait(pause) == StoreWait::Stopped) {
            return false;
        }
        attempt = folder.tryLock();
        return true;
    };

    u32 tries = 1;
    while (tries < StoreLimits::kLockTries && triesAgainAfter(StoreLimits::kLockPause)) {
        ++tries;
    }
    if (request.patience == LockPatience::WaitsForHolder && tries == StoreLimits::kLockTries &&
        attempt.outcome == FileLockOutcome::Held) {
        if (request.waitingBegins) {
            request.waitingBegins();
        }
        std::chrono::milliseconds left = end - clock.now();
        while (left.count() > 0 &&
               triesAgainAfter(std::min(left, StoreLimits::kWaitingLockPause))) {
            left = end - clock.now();
        }
    }
    return takingOf(std::move(attempt));
}

StoreLockProxy::StoreLockProxy(std::unique_ptr<const HeldStoreLock> taken) noexcept
    : m_taken(std::move(taken)) {}

bool StoreLockProxy::isStillAtItsName() const {
    m_hasMoved = m_hasMoved || !m_taken->isStillAtItsName();
    return !m_hasMoved;
}

} // namespace gdl
