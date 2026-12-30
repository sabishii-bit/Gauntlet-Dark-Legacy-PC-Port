#include "engine/addons/packing/ToldFindingAdapter.h"

#include <format>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

std::string shown(const RefusalValue& value) {
    switch (value.form) {
    case RefusalValueForm::Integer: return std::to_string(value.integer);
    case RefusalValueForm::Word: return std::string(AddonCodeFlyweight::spelling(value.word));
    default: return value.text;
    }
}

} // namespace

std::string ToldFindingAdapter::told(const Finding& finding) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    std::string line = finding.path.text() + (finding.part.empty() ? "" : "!" + finding.part);
    line += std::format(":{}:{} {}", finding.place.line, finding.place.column, row.spelling);
    for (usize index = 0; index < row.valueCount; ++index) {
        const RefusalValue& value = finding.values.at(index);
        if (value.form != RefusalValueForm::Absent) {
            line += std::format(" {}={}", row.valueSlots.at(index).name, shown(value));
        }
    }
    return line;
}

std::vector<std::string> ToldFindingAdapter::told(std::span<const Finding> findings) {
    std::vector<std::string> lines;
    for (const Finding& finding : findings) {
        lines.push_back(told(finding));
    }
    return lines;
}

} // namespace gdl::test
