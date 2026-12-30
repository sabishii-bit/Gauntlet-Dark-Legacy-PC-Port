#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Types.h"

namespace gdl::test {

class PlannedCallsBuilder {
public:
    PlannedCallsBuilder& endsWith(std::string_view code, const std::vector<PlannedCall>& calls);
    PlannedCallsBuilder& tellsAfter(std::string_view code, const std::vector<PlannedCall>& calls);
    PlannedCallsBuilder& goesOnAfter(const std::vector<PlannedCall>& calls);

    PlannedCallsBuilder& judgesTheRoot();
    PlannedCallsBuilder& takesTheLock();
    PlannedCallsBuilder& readsTheIndex(usize times);
    PlannedCallsBuilder& opensASettledStore();
    PlannedCallsBuilder& publishes();
    PlannedCallsBuilder& keepsTheDamagedList();
    PlannedCallsBuilder& keepsTheEarlierList();
    PlannedCallsBuilder& moves(std::string_view name, const std::vector<PlannedCall>& madeFirst);

    const std::vector<PlannedCall>& all() const { return m_calls; }

    static std::vector<PlannedCall> writingOf(std::string_view name);
    static std::vector<PlannedCall> hashOf(const std::string& name);

    static const PlannedCall kCompareLock;
    static const PlannedCall kListRoot;
    static const PlannedCall kListPackages;
    static const PlannedCall kListReceived;

private:
    PlannedCallsBuilder& writes(std::string_view name);
    PlannedCallsBuilder& add(const std::vector<PlannedCall>& calls,
                             const PlannedRefusalEnd& refused);

    std::vector<PlannedCall> m_calls;
};

} // namespace gdl::test
