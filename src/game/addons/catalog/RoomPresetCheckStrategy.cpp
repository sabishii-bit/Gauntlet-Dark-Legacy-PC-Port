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

std::optional<usize> fieldSetToASecondValue(const ProvidedEntry& entry,
                                            const PackageManifest& manifest) {
    const std::span earlier = std::span(manifest.provided).first(manifest.providedCount);
    for (usize field = 0; field < kFields.size(); ++field) {
        const EntryValue& value = entry.values.at(field);
        const auto setsAnotherValue = [&value, field](const ProvidedEntry& other) {
            const EntryValue& earlierValue = other.values.at(field);
            return other.kind == RoomPresetCheckStrategy::kKindNumber && earlierValue.given &&
                   earlierValue.number != value.number;
        };
        if (value.given && std::ranges::any_of(earlier, setsAnotherValue)) {
            return field;
        }
    }
    return std::nullopt;
}

} // namespace

std::span<const KindField> RoomPresetCheckStrategy::fields() noexcept {
    return kFields;
}

std::optional<KindEntryFault>
RoomPresetCheckStrategy::checkEntry(const ProvidedEntry& entry, const PackageManifest& manifest,
                                    const PackagePartTable& /*parts*/) const {
    if (entry.kind != kKindNumber) {
        return std::nullopt;
    }
    if (std::ranges::none_of(entry.values, &EntryValue::given)) {
        return KindEntryFault{.reason = AddonWord::NonePresent};
    }
    if (const std::optional<usize> field = fieldSetToASecondValue(entry, manifest)) {
        return KindEntryFault{.reason = AddonWord::SecondSet, .field = field};
    }
    return std::nullopt;
}

} // namespace gdl::game
