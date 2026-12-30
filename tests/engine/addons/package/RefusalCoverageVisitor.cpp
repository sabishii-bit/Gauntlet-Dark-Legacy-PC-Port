#include "engine/addons/package/RefusalCoverageVisitor.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

std::vector<RefusalAnswer> answersAskedBy(std::span<const AddonCodeRow> rows) {
    std::vector<RefusalAnswer> asked;
    for (const AddonCodeRow& row : rows) {
        const std::optional<usize> slot = RefusalVectorVisitor::reasonSlotOf(row);
        if (!slot.has_value()) {
            asked.push_back({.code = row.code});
            continue;
        }
        for (const AddonWord word : row.values()[*slot].words) {
            asked.push_back({.code = row.code, .word = word});
        }
    }
    return asked;
}

std::string spelled(const RefusalAnswer& answer) {
    std::string text(AddonCodeFlyweight::row(answer.code).spelling);
    if (answer.word != AddonWord::End) {
        text += " " + std::string(AddonCodeFlyweight::spelling(answer.word));
    }
    return text;
}

} // namespace

RefusalCoverageVisitor::RefusalCoverageVisitor(std::vector<RefusalAnswer> ofVectors,
                                               std::vector<RefusalAnswer> ofNamedTests,
                                               std::vector<RefusalAnswer> waiting)
    : m_ofVectors(std::move(ofVectors)), m_ofNamedTests(std::move(ofNamedTests)),
      m_waiting(std::move(waiting)) {}

std::vector<std::string> RefusalCoverageVisitor::visit(std::span<const AddonCodeRow> rows) const {
    std::vector<std::string> faults;
    const std::vector<RefusalAnswer> asked = answersAskedBy(rows);
    for (const RefusalAnswer& answer : asked) {
        const bool hasVector = std::ranges::contains(m_ofVectors, answer);
        const auto namedTests = std::ranges::count(m_ofNamedTests, answer);
        const auto waits = std::ranges::count(m_waiting, answer);
        if (waits > 1) {
            faults.push_back(spelled(answer) + " waits twice");
        }
        if (waits > 0 && (hasVector || namedTests > 0)) {
            faults.push_back(spelled(answer) + " is reached and still waits");
        }
        if (!hasVector && namedTests == 0) {
            if (waits == 0) {
                faults.push_back(spelled(answer) + " has no vector and no named test");
            }
        } else if (hasVector && namedTests > 0) {
            faults.push_back(spelled(answer) + " has a vector and a named test");
        } else if (namedTests > 1) {
            faults.push_back(spelled(answer) + " has more than one named test");
        }
    }
    for (const std::vector<RefusalAnswer>* answers : {&m_ofVectors, &m_ofNamedTests, &m_waiting}) {
        for (const RefusalAnswer& answer : *answers) {
            if (!std::ranges::contains(asked, answer)) {
                faults.push_back(spelled(answer) + " is asked by no row");
            }
        }
    }
    return faults;
}

} // namespace gdl::test
