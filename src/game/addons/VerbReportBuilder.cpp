#include "game/addons/VerbReportBuilder.h"

#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"

namespace gdl::game {

namespace {

using Json = nlohmann::ordered_json;

constexpr int kReportFormat = 1;
constexpr int kOnOneLine = -1;
constexpr bool kAsciiOnly = true;
constexpr std::string_view kVerbDashes = "--";

std::string_view resultWord(AddonVerbResult result, const AddonVerbRow& verb) {
    switch (result) {
    case AddonVerbResult::Performed: return verb.successResult;
    case AddonVerbResult::Refused: return "refused";
    case AddonVerbResult::Usage: return "usage";
    case AddonVerbResult::Failed: break;
    }
    return "failed";
}

Json valuesOf(const Finding& finding, const AddonCodeRow& row) {
    Json values = Json::object();
    for (usize slot = 0; slot < row.valueCount; ++slot) {
        const RefusalValue& value = finding.values.at(slot);
        const std::string name(row.valueSlots.at(slot).name);
        switch (value.form) {
        case RefusalValueForm::Integer: values[name] = value.integer; break;
        case RefusalValueForm::Word: values[name] = AddonCodeFlyweight::spelling(value.word); break;
        case RefusalValueForm::Text: values[name] = value.text; break;
        case RefusalValueForm::Absent: break;
        }
    }
    return values;
}

Json entryOf(const Finding& finding) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    Json entry = Json::object();
    entry["path"] = finding.path.text();
    if (!finding.part.empty()) {
        entry["part"] = finding.part;
    }
    entry["line"] = finding.place.line;
    entry["column"] = finding.place.column;
    entry["severity"] = AddonCodeFlyweight::spelling(row.severity);
    entry["code"] = row.spelling;
    entry["values"] = valuesOf(finding, row);
    return entry;
}

void addWhenGiven(Json& data, const char* name, const std::optional<std::string>& text) {
    if (text) {
        data[name] = *text;
    }
}

Json dataOf(const AcceptedAddon& accepted) {
    Json data = Json::object();
    data["package"] = accepted.package;
    data["addon"] = accepted.addon;
    data["title"] = accepted.title;
    data["version"] = accepted.version;
    addWhenGiven(data, "author", accepted.author);
    addWhenGiven(data, "summary", accepted.summary);
    addWhenGiven(data, "license", accepted.license);
    data["class"] = AddonCodeFlyweight::spelling(accepted.packageClass);
    data["kinds"] = accepted.kinds;
    data["bytes"] = accepted.bytes;
    data["scripts"] = accepted.scripts;
    data["save"] = AddonCodeFlyweight::spelling(accepted.saveEffect);
    return data;
}

} // namespace

std::string VerbReportBuilder::build(const VerbReport& report) {
    const AddonVerbRow& verb = AddonVerbFlyweight::verb(report.verb);
    Json envelope = Json::object();
    envelope["report"] = kReportFormat;
    envelope["verb"] = verb.name.substr(kVerbDashes.size());
    envelope["game"] = report.gameVersion.substr(0, kMostReportedVersionLetters);
    envelope["result"] = resultWord(report.result, verb);
    if (report.result == AddonVerbResult::Refused && report.firstError) {
        envelope["refusal"] = AddonCodeFlyweight::row(*report.firstError).spelling;
    }
    if (report.result != AddonVerbResult::Usage && report.judgedPath) {
        envelope["path"] = report.judgedPath->text();
    }
    Json findings = Json::array();
    for (const Finding& finding : report.findings) {
        findings.push_back(entryOf(finding));
    }
    envelope["findings"] = findings;
    if (report.result == AddonVerbResult::Performed && report.accepted) {
        envelope["data"] = dataOf(*report.accepted);
    }
    return envelope.dump(kOnOneLine, ' ', kAsciiOnly, Json::error_handler_t::replace) + "\n";
}

} // namespace gdl::game
