#include "game/menu/addons/AddonPageRowBuilder.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"

#include "game/menu/addons/AddonPageContent.h"

namespace gdl::game {

namespace {

struct KindNameRow {
    std::string_view name;
    AddonPageKind kind = AddonPageKind::StageList;
};

constexpr std::array kKindNames{
    KindNameRow{.name = "stage-list", .kind = AddonPageKind::StageList},
    KindNameRow{.name = "room-preset", .kind = AddonPageKind::RoomPreset},
};

bool isKnownKind(std::string_view name) {
    return std::ranges::contains(kKindNames, name, &KindNameRow::name);
}

std::vector<AddonPageKind> kindsOf(std::span<const std::string> names) {
    std::vector<AddonPageKind> kinds;
    if (!std::ranges::all_of(names, isKnownKind)) {
        return kinds;
    }
    for (const KindNameRow& row : kKindNames) {
        if (std::ranges::contains(names, row.name)) {
            kinds.push_back(row.kind);
        }
    }
    return kinds;
}

std::optional<AddonPageSaves> savesOf(SaveEffect effect) {
    if (effect == SaveEffect::None || effect == SaveEffect::Play) {
        return AddonPageSaves::AsUsual;
    }
    return std::nullopt;
}

bool isLeftOutOrStopped(AddonRowState state) {
    return state == AddonRowState::LeftOut || state == AddonRowState::Stopped;
}

std::optional<std::string> presentReasonOf(const AddonRow& row) {
    if (row.state == AddonRowState::Mounted) {
        return row.note;
    }
    return isLeftOutOrStopped(row.state) ? row.code : std::nullopt;
}

AddonPageRow rowOf(const AddonRow& row) {
    std::optional<std::string> code = presentReasonOf(row);
    const bool needsAttention = isLeftOutOrStopped(row.state) || code.has_value();
    return {.addon = row.addon,
            .state = row.state,
            .kinds = kindsOf(row.kinds),
            .saves = savesOf(row.saveEffect),
            .code = std::move(code),
            .needsAttention = needsAttention};
}

std::optional<AddonPageRunLine> runLineOf(const MountedAddonList& list) {
    if (!list.mode.has_value() || (list.mode == StoreMode::Writer && !list.settled)) {
        return AddonPageRunLine{.line = AddonPageLine::Loading};
    }
    if (list.mode == StoreMode::Waiting) {
        return AddonPageRunLine{.line = AddonPageLine::Waiting};
    }
    if (list.mode == StoreMode::Unavailable) {
        return AddonPageRunLine{.line = AddonPageLine::Unavailable, .code = list.modeCode};
    }
    if (list.rows.empty()) {
        return AddonPageRunLine{.line = AddonPageLine::NoneOn};
    }
    return std::nullopt;
}

} // namespace

AddonPageContent AddonPageRowBuilder::contentOf(const MountedAddonList* list) {
    AddonPageContent content;
    if (list == nullptr) {
        content.lines.push_back({.line = AddonPageLine::NoneOn});
        return content;
    }
    if (std::optional<AddonPageRunLine> line = runLineOf(*list); line.has_value()) {
        content.lines.push_back(*std::move(line));
    }
    for (const AddonRow& row : list->rows) {
        content.rows.push_back(rowOf(row));
        if (isLeftOutOrStopped(row.state)) {
            ++content.notLoaded;
        }
    }
    return content;
}

} // namespace gdl::game
