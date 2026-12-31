#include "game/menu/addons/AddonPageWordFlyweight.h"

#include <array>
#include <span>
#include <string_view>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLimits.h"

namespace gdl::game {

namespace {

constexpr AddonPageWordRow plain(AddonPageWord word, std::string_view id, usize longest) {
    return {.word = word, .id = id, .longest = longest, .placeholders = 0};
}

constexpr AddonPageWordRow filled(AddonPageWord word, std::string_view id, usize longest) {
    return {.word = word, .id = id, .longest = longest, .placeholders = 1};
}

constexpr std::array kWords{
    plain(AddonPageWord::Title, "addons.title", AddonPageLimits::kLongestTitle),
    plain(AddonPageWord::Pending, "addons.state.pending", AddonPageLimits::kLongestStateWord),
    plain(AddonPageWord::Mounted, "addons.state.mounted", AddonPageLimits::kLongestStateWord),
    plain(AddonPageWord::LeftOut, "addons.state.leftOut", AddonPageLimits::kLongestStateWord),
    plain(AddonPageWord::Stopped, "addons.state.stopped", AddonPageLimits::kLongestStateWord),
    filled(AddonPageWord::Contents, "addons.contents", AddonPageLimits::kLongestContentsPattern),
    plain(AddonPageWord::StageListKind, "addons.kind.stageList", AddonPageLimits::kLongestKindWord),
    plain(AddonPageWord::RoomPresetKind, "addons.kind.roomPreset",
          AddonPageLimits::kLongestKindWord),
    plain(AddonPageWord::UsualSaves, "addons.saves.usual", AddonPageLimits::kLongestSavesLine),
    plain(AddonPageWord::NoneOn, "addons.none", AddonPageLimits::kLongestRunLine),
    plain(AddonPageWord::Loading, "addons.loading", AddonPageLimits::kLongestRunLine),
    plain(AddonPageWord::Waiting, "addons.waiting", AddonPageLimits::kLongestRunLine),
    plain(AddonPageWord::Unavailable, "addons.unavailable",
          AddonPageLimits::kLongestUnavailableLine),
    plain(AddonPageWord::Back, "addons.back", AddonPageLimits::kLongestButton),
    filled(AddonPageWord::NotLoadedCount, "addons.notLoaded",
           AddonPageLimits::kLongestCountPattern),
};

AddonPageWord wordOf(AddonRowState state) {
    switch (state) {
    case AddonRowState::Pending: return AddonPageWord::Pending;
    case AddonRowState::Mounted: return AddonPageWord::Mounted;
    case AddonRowState::Stopped: return AddonPageWord::Stopped;
    case AddonRowState::LeftOut: break;
    }
    return AddonPageWord::LeftOut;
}

AddonPageWord wordOf(AddonPageKind kind) {
    switch (kind) {
    case AddonPageKind::StageList: return AddonPageWord::StageListKind;
    case AddonPageKind::RoomPreset: break;
    }
    return AddonPageWord::RoomPresetKind;
}

AddonPageWord wordOf(AddonPageSaves saves) {
    switch (saves) {
    case AddonPageSaves::AsUsual: break;
    }
    return AddonPageWord::UsualSaves;
}

AddonPageWord wordOf(AddonPageLine line) {
    switch (line) {
    case AddonPageLine::Loading: return AddonPageWord::Loading;
    case AddonPageLine::Waiting: return AddonPageWord::Waiting;
    case AddonPageLine::NoneOn: return AddonPageWord::NoneOn;
    case AddonPageLine::Unavailable: break;
    }
    return AddonPageWord::Unavailable;
}

} // namespace

std::span<const AddonPageWordRow> AddonPageWordFlyweight::rows() {
    return kWords;
}

const AddonPageWordRow& AddonPageWordFlyweight::row(AddonPageWord word) {
    return kWords.at(static_cast<usize>(word));
}

const AddonPageWordRow& AddonPageWordFlyweight::of(AddonRowState state) {
    return row(wordOf(state));
}

const AddonPageWordRow& AddonPageWordFlyweight::of(AddonPageKind kind) {
    return row(wordOf(kind));
}

const AddonPageWordRow& AddonPageWordFlyweight::of(AddonPageSaves saves) {
    return row(wordOf(saves));
}

const AddonPageWordRow& AddonPageWordFlyweight::of(AddonPageLine line) {
    return row(wordOf(line));
}

} // namespace gdl::game
