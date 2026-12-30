#include "engine/addons/package/RefusalVectorVisitor.h"

#include <exception>
#include <string_view>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"

namespace gdl::test {

namespace {

struct Reading {
    std::optional<PackageRefusal> refusal;
    AllocationAccount account;
};

Reading readingOf(const RefusalVectorVisitor::Reader& reader, std::span<const u8> bytes,
                  const RefusalVector& vector) {
    Reading reading;
    AllocationLedgerObserver ledger;
    reading.refusal = reader(bytes, vector);
    reading.account = ledger.finish();
    return reading;
}

AddonWord reasonOf(const PackageRefusal& refusal) {
    const std::optional<usize> slot =
        RefusalVectorVisitor::reasonSlotOf(AddonCodeFlyweight::row(refusal.code));
    return slot.has_value() ? refusal.values.at(*slot).word : AddonWord::End;
}

std::string spelled(AddonWord word) {
    return word == AddonWord::End ? "none" : std::string(AddonCodeFlyweight::spelling(word));
}

void judgeDetail(const PackageRefusal& refusal, const RefusalDetail& detail,
                 std::vector<std::string>& faults) {
    if (refusal.place != detail.place) {
        faults.push_back("the place is " +
                         (refusal.place ? std::to_string(*refusal.place) : std::string("none")));
    }
    if (refusal.values != detail.values) {
        faults.emplace_back("the values differ");
    }
}

void judgeRefusal(const PackageRefusal& refusal, const RefusalVector& vector,
                  std::vector<std::string>& faults) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(refusal.code);
    if (refusal.code != vector.code) {
        faults.push_back("the code is " + std::string(row.spelling));
    }
    if (row.family == "intake") {
        faults.emplace_back("the reader failed instead of refusing");
    }
    if (const AddonWord reason = reasonOf(refusal); reason != vector.word) {
        faults.push_back("the reason is " + spelled(reason));
    }
    if (refusal.code == vector.code) {
        for (const std::string& value : RefusalVectorVisitor::valuesLeftOutOf(refusal)) {
            faults.push_back("no value is given for " + value);
        }
    }
    if (vector.detail.has_value()) {
        judgeDetail(refusal, *vector.detail, faults);
    }
}

} // namespace

RefusalVectorVisitor::RefusalVectorVisitor(Reader reader) : m_reader(std::move(reader)) {}

std::vector<std::string> RefusalVectorVisitor::visit(const RefusalVector& vector) const {
    const std::vector<u8> bytes = vector.build();
    try {
        const Reading first = readingOf(m_reader, bytes, vector);
        const Reading second = readingOf(m_reader, bytes, vector);
        std::vector<std::string> faults = memoryFaults(first.account);
        if (first.refusal.has_value()) {
            judgeRefusal(*first.refusal, vector, faults);
        } else {
            faults.emplace_back("the package is accepted");
        }
        if (first.refusal != second.refusal) {
            faults.emplace_back("the second reading differs");
        }
        return faults;
    } catch (const std::exception& error) {
        return {std::string("an exception left the reader: ") + error.what()};
    }
}

std::optional<usize> RefusalVectorVisitor::reasonSlotOf(const AddonCodeRow& row) {
    const std::span<const AddonValueRow> values = row.values();
    for (usize index = 0; index < values.size(); ++index) {
        if (values[index].name == "reason" || values[index].name == "axis") {
            return index;
        }
    }
    return std::nullopt;
}

std::vector<std::string> RefusalVectorVisitor::valuesLeftOutOf(const PackageRefusal& refusal) {
    const std::span<const AddonValueRow> values = AddonCodeFlyweight::row(refusal.code).values();
    std::vector<std::string> leftOut;
    for (usize index = 0; index < values.size(); ++index) {
        if (!values[index].mayBeAbsent &&
            refusal.values.at(index).form == RefusalValueForm::Absent) {
            leftOut.emplace_back(values[index].name);
        }
    }
    return leftOut;
}

std::vector<std::string> RefusalVectorVisitor::memoryFaults(const AllocationAccount& account) {
    std::vector<std::string> faults;
    if (account.largestRequest > IntakeMemoryCeiling::kLargestRequest) {
        faults.push_back("one request of " + std::to_string(account.largestRequest) + " bytes");
    }
    if (account.totalRequested > IntakeMemoryCeiling::kWorkingSet) {
        faults.push_back("requests of " + std::to_string(account.totalRequested) + " bytes in all");
    }
    if (std::cmp_greater_equal(account.peakLive, IntakeMemoryCeiling::kWorkingSet)) {
        faults.push_back("a peak of " + std::to_string(account.peakLive) + " bytes");
    }
    return faults;
}

} // namespace gdl::test
