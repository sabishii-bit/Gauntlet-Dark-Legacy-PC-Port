#include "engine/addons/store/StoreClockProxy.h"

#include <chrono>
#include <utility>
#include <vector>

#include "engine/addons/store/StoreClock.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

constexpr std::chrono::milliseconds kFirstReading{1'000'000};

} // namespace

StoreClockProxy& StoreClockProxy::setDay(u32 day) {
    m_day = day;
    return *this;
}

StoreClockProxy& StoreClockProxy::meetAtEachWait(MeetingPoint meetingPoint) {
    m_meetingPoint = std::move(meetingPoint);
    return *this;
}

void StoreClockProxy::advance(std::chrono::milliseconds span) {
    m_elapsed += span;
}

void StoreClockProxy::stop() {
    m_isStopped = true;
}

u32 StoreClockProxy::today() const {
    return m_day;
}

std::chrono::milliseconds StoreClockProxy::now() const {
    return kFirstReading + m_elapsed;
}

StoreWait StoreClockProxy::wait(std::chrono::milliseconds pause) {
    if (m_isStopped) {
        return StoreWait::Stopped;
    }
    m_pauses.push_back(pause);
    advance(pause);
    if (m_meetingPoint) {
        m_meetingPoint(m_elapsed);
    }
    return m_isStopped ? StoreWait::Stopped : StoreWait::Passed;
}

std::chrono::milliseconds StoreClockProxy::elapsed() const noexcept {
    return m_elapsed;
}

const std::vector<std::chrono::milliseconds>& StoreClockProxy::pauses() const noexcept {
    return m_pauses;
}

} // namespace gdl::test
