#include "game/addons/catalog/RoomPresetCheckStrategy.h"

#include <algorithm>
#include <array>

#include "engine/addons/package/AddonCode.h"

#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::game {

namespace {

constexpr std::array kFields{
    KindField{.key = "difficulty",
              .form = KindFieldForm::Word,
              .firstLevel = 1,
              .words = KnownWordFlyweight::kDifficulties},
    KindField{.key = "camera",
              .form = KindFieldForm::Word,
              .firstLevel = 1,
              .words = KnownWordFlyweight::kCameras},
    KindField{.key = "friendly-fire",
              .form = KindFieldForm::Word,
              .firstLevel = 1,
              .words = KnownWordFlyweight::kFriendlyFires},
    KindField{.key = "auto-melee", .form = KindFieldForm::Boolean, .firstLevel = 1},
    KindField{.key = "auto-activate", .form = KindFieldForm::Boolean, .firstLevel = 1},
    KindField{.key = "expanded-shop", .form = KindFieldForm::Boolean, .firstLevel = 1},
    KindField{.key = "auto-aim", .form = KindFieldForm::Boolean, .firstLevel = 1},
};

static_assert(kFields.size() <= kMostEntryValues);

} // namespace

std::span<const KindField> RoomPresetCheckStrategy::fields() noexcept {
    return kFields;
}

std::optional<KindEntryFault>
RoomPresetCheckStrategy::checkEntry(const ProvidedEntry& entry, const PackageManifest& /*manifest*/,
                                    const PackagePartTable& /*parts*/) const {
    if (entry.kind != kKindNumber || std::ranges::any_of(entry.values, &EntryValue::given)) {
        return std::nullopt;
    }
    return KindEntryFault{.reason = AddonWord::NonePresent};
}

} // namespace gdl::game
