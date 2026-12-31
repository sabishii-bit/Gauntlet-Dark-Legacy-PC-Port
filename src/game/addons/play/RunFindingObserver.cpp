#include "game/addons/play/RunFindingObserver.h"

#include <array>
#include <format>
#include <string_view>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Log.h"
#include "engine/platform/BinaryOutputAdapter.h"

#include "game/addons/FindingLineBuilder.h"
#include "game/addons/PipeSignalMemento.h"

namespace gdl::game {

namespace {

constexpr std::string_view kLevelValue = "level";
constexpr std::string_view kClashingThingValue = "thing";
constexpr std::string_view kClashingAddonValue = "first";

std::string_view spelling(PlacementWord word) {
    switch (word) {
    case PlacementWord::Placed: return "placed";
    case PlacementWord::Travel: return "travel";
    case PlacementWord::Pool: return "pool";
    case PlacementWord::Limit: return "limit";
    case PlacementWord::Lane: return "lane";
    case PlacementWord::Stage: return "stage";
    case PlacementWord::Form: return "form";
    case PlacementWord::Bounds: return "bounds";
    case PlacementWord::Name: return "name";
    }
    return "unknown";
}

std::string escaped(std::string_view text) {
    return FileNameTextAdapter::fromBytes(text).text();
}

std::string placeText(std::string_view level) {
    return level.empty() ? std::string() : " in " + escaped(level);
}

std::string textOfValue(const SetFinding& finding, std::string_view name) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    for (usize slot = 0; slot < row.valueCount; ++slot) {
        if (row.valueSlots.at(slot).name == name) {
            return finding.values.at(slot).text;
        }
    }
    return {};
}

Finding neverAnError(AddonCode code) {
    return {.code = code, .lowered = LoweredSeverity::Warning};
}

log::Level levelOf(const Finding& finding) {
    return finding.severity() == AddonCodeSeverity::Note ? log::Level::Info : log::Level::Warn;
}

} // namespace

RunFindingObserver::RunFindingObserver(std::FILE* output, const RunnableAddon* folder)
    : m_output(output), m_folder(printedFolder(folder)) {}

void RunFindingObserver::takeFinding(const PlayFinding& finding) {
    const AddonCodeRow& row = AddonCodeFlyweight::row(finding.code);
    Finding told = neverAnError(finding.code);
    bool holdsTheLevel = false;
    for (usize slot = 0; slot < row.valueCount; ++slot) {
        const bool isTheLevel = row.valueSlots.at(slot).name == kLevelValue;
        told.values.at(slot) =
            RefusalValue::ofText(escaped(isTheLevel ? finding.level : finding.subject));
        holdsTheLevel = holdsTheLevel || isTheLevel;
    }
    tell({.addon = packageIdText(finding.addon),
          .told = std::string(row.spelling),
          .subject = finding.subject,
          .level = finding.level},
         told, holdsTheLevel ? std::string() : placeText(finding.level));
}

void RunFindingObserver::takeFinding(const SetFinding& finding) {
    Finding told = neverAnError(finding.code);
    told.values = finding.values;
    for (RefusalValue& value : told.values) {
        value.text = escaped(value.text);
    }
    const bool isAClash = finding.code == AddonCode::DefinitionClash;
    tell({.addon = packageIdText(finding.id),
          .told = std::string(AddonCodeFlyweight::row(finding.code).spelling),
          .subject = isAClash ? textOfValue(finding, kClashingThingValue) : std::string(),
          .level = textOfValue(finding, isAClash ? kClashingAddonValue : kLevelValue)},
         told, {});
}

void RunFindingObserver::takePlacement(const PlacementNote& note) {
    const std::string addon = packageIdText(note.addon);
    const std::string word(spelling(note.word));
    const std::lock_guard lock(m_mutex);
    if (!m_told.insert({.addon = addon, .told = word, .subject = note.entry, .level = note.level})
             .second) {
        return;
    }
    const bool isPlaced = note.word == PlacementWord::Placed;
    log::write(isPlaced ? log::Level::Info : log::Level::Warn,
               std::format("add-on {}: placed {} of {} by {}{}{}", addon, note.placed, note.asked,
                           escaped(note.entry), placeText(note.level),
                           isPlaced ? std::string() : ": " + word));
}

std::optional<RunFindingObserver::PrintedFolder>
RunFindingObserver::printedFolder(const RunnableAddon* folder) {
    if (folder == nullptr) {
        return std::nullopt;
    }
    return PrintedFolder{.id = packageIdText(folder->package->identity.id),
                         .path = folder->folderPath};
}

void RunFindingObserver::tell(const Cause& cause, const Finding& finding,
                              const std::string& place) {
    const std::lock_guard lock(m_mutex);
    if (!m_told.insert(cause).second) {
        return;
    }
    log::write(levelOf(finding), std::format("add-on {}: {}{}", cause.addon,
                                             FindingLineBuilder::codeAndValues(finding), place));
    if (m_folder && m_folder->id == cause.addon) {
        print(finding);
    }
}

void RunFindingObserver::print(Finding finding) {
    if (m_output == nullptr || m_printed > PackageLimits::kMostFindings) {
        return;
    }
    if (m_printed == PackageLimits::kMostFindings) {
        finding = Finding{.code = AddonCode::CheckTruncated};
    }
    ++m_printed;
    finding.path = m_folder->path;
    write(FindingLineBuilder::build(finding));
}

void RunFindingObserver::write(const std::string& line) {
    const PipeSignalMemento pipeSignal;
    const BinaryOutputAdapter binaryOutput(m_output);
    if (std::fputs(line.c_str(), m_output) < 0 || std::fflush(m_output) != 0) {
        m_output = nullptr;
        log::warn("what the add-on's folder meets can no longer be written to standard output and "
                  "is told in the log alone");
    }
}

} // namespace gdl::game
