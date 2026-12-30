#include "engine/addons/store/RefusalRetryStrategy.h"

#include <chrono>
#include <optional>

#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

bool mayPass(const SystemRefusal& refusal) {
    const RefusalMeaning meaning = refusal.meaning();
    return meaning == RefusalMeaning::Held || meaning == RefusalMeaning::Denied;
}

} // namespace

RefusalRetryStrategy::RefusalRetryStrategy(StoreClock& clock, RefusalPatience patience) noexcept
    : m_clock(clock), m_patience(patience) {}

bool RefusalRetryStrategy::waitsForAnotherTry(const std::optional<SystemRefusal>& refusal,
                                              std::chrono::milliseconds end) const {
    return m_patience == RefusalPatience::TriesAgain && refusal.has_value() && mayPass(*refusal) &&
           m_clock.now() < end && m_clock.wait(StoreLimits::kRefusalPause) == StoreWait::Passed;
}

} // namespace gdl
