#include "game/addons/play/RoomPresetBuilder.h"

#include <algorithm>
#include <iterator>
#include <span>

#include "engine/addons/package/PackageKind.h"

#include "game/addons/catalog/RoomPresetCheckStrategy.h"

namespace gdl::game {

RoomPresetBuilder& RoomPresetBuilder::add(const PackageManifest& manifest) {
    for (const ProvidedEntry& entry : std::span(manifest.provided).first(manifest.providedCount)) {
        if (entry.kind != RoomPresetCheckStrategy::kKindNumber) {
            continue;
        }
        for (usize place = 0; place < m_numbers.size(); ++place) {
            const EntryValue& value = entry.values.at(place);
            if (value.given && !m_numbers.at(place)) {
                m_numbers.at(place) = value.number;
            }
        }
    }
    return *this;
}

std::optional<std::string_view>
RoomPresetBuilder::fieldSetOtherwiseIn(const RoomPresetBuilder& other) const {
    usize place = 0;
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        const std::optional<s64>& mine = m_numbers.at(place);
        const std::optional<s64>& theirs = other.m_numbers.at(place);
        if (mine && theirs && *mine != *theirs) {
            return field.key;
        }
        ++place;
    }
    return std::nullopt;
}

RoomPresetValues RoomPresetBuilder::build() const {
    return {.difficulty = wordOf("difficulty"),
            .camera = wordOf("camera"),
            .friendlyFire = wordOf("friendly-fire"),
            .autoMelee = switchOf("auto-melee"),
            .autoActivate = switchOf("auto-activate"),
            .expandedShop = switchOf("expanded-shop"),
            .autoAim = switchOf("auto-aim")};
}

std::optional<s64> RoomPresetBuilder::numberOf(std::string_view field) const {
    const std::span fields = RoomPresetCheckStrategy::fields();
    const auto found = std::ranges::find(fields, field, &KindField::key);
    if (found == fields.end()) {
        return std::nullopt;
    }
    return m_numbers.at(static_cast<usize>(std::ranges::distance(fields.begin(), found)));
}

std::optional<u8> RoomPresetBuilder::wordOf(std::string_view field) const {
    return numberOf(field).transform([](s64 number) { return static_cast<u8>(number); });
}

std::optional<bool> RoomPresetBuilder::switchOf(std::string_view field) const {
    return numberOf(field).transform([](s64 number) { return number != 0; });
}

} // namespace gdl::game
