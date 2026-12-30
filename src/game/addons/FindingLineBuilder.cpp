#include "game/addons/FindingLineBuilder.h"

#include <string>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::game {

namespace {

std::string textOf(const RefusalValue& value) {
    switch (value.form) {
    case RefusalValueForm::Integer: return std::to_string(value.integer);
    case RefusalValueForm::Word: return std::string(AddonCodeFlyweight::spelling(value.word));
    case RefusalValueForm::Text: return value.text;
    case RefusalValueForm::Absent: break;
    }
    return {};
}

} // namespace

std::string FindingLineBuilder::build(const Finding& finding) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    std::string line = finding.path.text();
    if (!finding.part.empty()) {
        line += '!';
        line += finding.part;
    }
    line += ':' + std::to_string(finding.place.line);
    line += ':' + std::to_string(finding.place.column);
    line += ' ';
    line += AddonCodeFlyweight::spelling(finding.severity());
    line += ' ';
    line += row.spelling;
    for (usize slot = 0; slot < row.valueCount; ++slot) {
        const RefusalValue& value = finding.values.at(slot);
        if (value.form == RefusalValueForm::Absent) {
            continue;
        }
        line += ' ';
        line += row.valueSlots.at(slot).name;
        line += '=' + textOf(value);
    }
    line += '\n';
    return line;
}

} // namespace gdl::game
