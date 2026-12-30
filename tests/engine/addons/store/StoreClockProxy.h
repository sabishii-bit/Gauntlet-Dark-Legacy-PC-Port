#pragma once

#include <chrono>
#include <functional>
#include <vector>

#include "engine/addons/store/StoreClock.h"
#include "engine/core/Types.h"

namespace gdl::test {

class StoreClockProxy final : public StoreClock {
public:
    using MeetingPoint = std::function<void(std::chrono::milliseconds elapsed)>;

    StoreClockProxy& setDay(u32 day);
    StoreClockProxy& meetAtEachWait(MeetingPoint meetingPoint);
    void advance(std::chrono::milliseconds span);
    void stop();

    u32 today() const override;
    std::chrono::milliseconds now() const override;
    StoreWait wait(std::chrono::milliseconds pause) override;

    std::chrono::milliseconds elapsed() const noexcept;
    const std::vector<std::chrono::milliseconds>& pauses() const noexcept;

private:
    u32 m_day = 0;
    std::chrono::milliseconds m_elapsed{0};
    std::vector<std::chrono::milliseconds> m_pauses;
    MeetingPoint m_meetingPoint;
    bool m_isStopped = false;
};

} // namespace gdl::test
