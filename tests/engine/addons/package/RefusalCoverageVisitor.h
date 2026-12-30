#pragma once

#include <span>
#include <string>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"

namespace gdl::test {

struct RefusalAnswer {
    AddonCode code = AddonCode::End;
    AddonWord word = AddonWord::End;

    bool operator==(const RefusalAnswer&) const = default;
};

class RefusalCoverageVisitor {
public:
    RefusalCoverageVisitor(std::vector<RefusalAnswer> ofVectors,
                           std::vector<RefusalAnswer> ofNamedTests,
                           std::vector<RefusalAnswer> waiting = {});

    std::vector<std::string> visit(std::span<const AddonCodeRow> rows) const;

private:
    std::vector<RefusalAnswer> m_ofVectors;
    std::vector<RefusalAnswer> m_ofNamedTests;
    std::vector<RefusalAnswer> m_waiting;
};

} // namespace gdl::test
