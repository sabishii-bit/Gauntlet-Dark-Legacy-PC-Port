#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

#include "game/addons/play/RoomPresetValues.h"

namespace gdl::game {

class RoomPresetBuilder {
public:
    RoomPresetBuilder& add(const PackageManifest& manifest);

    std::optional<std::string_view> fieldSetOtherwiseIn(const RoomPresetBuilder& other) const;
    RoomPresetValues build() const;

private:
    std::optional<s64> numberOf(std::string_view field) const;
    std::optional<u8> wordOf(std::string_view field) const;
    std::optional<bool> switchOf(std::string_view field) const;

    std::array<std::optional<s64>, kMostEntryValues> m_numbers{};
};

} // namespace gdl::game
