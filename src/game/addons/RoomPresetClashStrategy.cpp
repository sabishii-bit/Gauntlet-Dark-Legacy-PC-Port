#include "game/addons/RoomPresetClashStrategy.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredLabels.h"

#include "game/addons/catalog/RoomPresetCheckStrategy.h"

namespace gdl::game {

namespace {

constexpr std::string_view kRoomPresetKind = "room-preset";

const StoredPresetField* fieldNamed(const StoreEntry& entry, std::string_view name) {
    const std::vector<StoredPresetField>& preset = entry.labels.preset;
    const auto found = std::ranges::find(preset, name, &StoredPresetField::name);
    return found == preset.end() ? nullptr : &*found;
}

} // namespace

std::optional<EnableConflict> RoomPresetClashStrategy::conflictOf(const StoreEntry& earlier,
                                                                  const StoreEntry& later) const {
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        const StoredPresetField* const first = fieldNamed(earlier, field.key);
        const StoredPresetField* const second = fieldNamed(later, field.key);
        if (first != nullptr && second != nullptr && first->value != second->value) {
            return EnableConflict{.kind = std::string(kRoomPresetKind),
                                  .thing = std::string(field.key),
                                  .first = earlier.id,
                                  .second = later.id};
        }
    }
    return std::nullopt;
}

} // namespace gdl::game
