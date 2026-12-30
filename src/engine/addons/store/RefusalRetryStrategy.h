#pragma once

#include <chrono>
#include <concepts>
#include <optional>

#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class RefusalPatience : u8 { TriesAgain, FinalAtOnce };

#ifdef _WIN32
inline constexpr RefusalPatience kSystemRefusalPatience = RefusalPatience::TriesAgain;
#else
inline constexpr RefusalPatience kSystemRefusalPatience = RefusalPatience::FinalAtOnce;
#endif

class RefusalRetryStrategy {
public:
    explicit RefusalRetryStrategy(StoreClock& clock,
                                  RefusalPatience patience = kSystemRefusalPatience) noexcept;

    template <std::invocable Act> auto run(Act act) const {
        const std::chrono::milliseconds end = m_clock.now() + StoreLimits::kLongestRefusalWait;
        auto answer = act();
        while (waitsForAnotherTry(refusalOf(answer), end)) {
            answer = act();
        }
        return answer;
    }

private:
    template <typename Answer>
    static const std::optional<SystemRefusal>& refusalOf(const Answer& answer) {
        if constexpr (requires { answer.change; }) {
            return answer.change.refusal;
        } else if constexpr (requires { answer.found; }) {
            return answer.found.refusal;
        } else if constexpr (requires { answer.folder; }) {
            return answer.folder.refusal;
        } else {
            return answer.refusal;
        }
    }

    bool waitsForAnotherTry(const std::optional<SystemRefusal>& refusal,
                            std::chrono::milliseconds end) const;

    StoreClock& m_clock;
    RefusalPatience m_patience;
};

} // namespace gdl
