#include "engine/addons/package/ToldRefusalAdapter.h"

#include "engine/addons/AddonCodeFlyweight.h"

namespace gdl::test {

namespace {

std::string shown(const RefusalValue& value) {
    switch (value.form) {
    case RefusalValueForm::Absent: return "-";
    case RefusalValueForm::Integer: return std::to_string(value.integer);
    case RefusalValueForm::Word: return std::string(AddonCodeFlyweight::spelling(value.word));
    case RefusalValueForm::Text: return "'" + value.text + "'";
    }
    return "?";
}

} // namespace

std::string ToldRefusalAdapter::told(const PackageRefusal& refusal) {
    std::string text(AddonCodeFlyweight::row(refusal.code).spelling);
    text += "@" + (refusal.place.has_value() ? std::to_string(*refusal.place) : "-");
    std::string skipped;
    for (const RefusalValue& value : refusal.values) {
        skipped += " " + shown(value);
        if (value.form != RefusalValueForm::Absent) {
            text += skipped;
            skipped.clear();
        }
    }
    return text;
}

std::vector<std::string> ToldRefusalAdapter::told(std::span<const PackageRefusal> refusals) {
    std::vector<std::string> lines;
    lines.reserve(refusals.size());
    for (const PackageRefusal& refusal : refusals) {
        lines.push_back(told(refusal));
    }
    return lines;
}

} // namespace gdl::test
