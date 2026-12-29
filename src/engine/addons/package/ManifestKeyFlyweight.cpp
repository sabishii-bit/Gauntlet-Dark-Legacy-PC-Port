#include "engine/addons/package/ManifestKeyFlyweight.h"

#include <array>

namespace gdl {

namespace {

constexpr std::array kManifestRows{
    JsonKeyRow{.key = "format", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "id", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "version", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "api", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "draft", .firstLevel = 1},
    JsonKeyRow{.key = "title", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "author", .firstLevel = 1},
    JsonKeyRow{.key = "summary", .firstLevel = 1},
    JsonKeyRow{.key = "license", .firstLevel = 1},
    JsonKeyRow{.key = "game", .firstLevel = 1},
    JsonKeyRow{.key = "expansions", .firstLevel = 1, .emptyMark = EmptyMark::MeansAbsent},
    JsonKeyRow{.key = "uses", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "provides", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "assets", .firstLevel = 2, .emptyMark = EmptyMark::MeansAbsent},
    JsonKeyRow{.key = "palette", .firstLevel = 1, .emptyMark = EmptyMark::MeansAbsent},
    JsonKeyRow{.key = "settings", .firstLevel = 1, .emptyMark = EmptyMark::MeansAbsent},
};

constexpr std::array kManifestKeys{
    ManifestKey::Format,   ManifestKey::Id,     ManifestKey::Version,    ManifestKey::Api,
    ManifestKey::Draft,    ManifestKey::Title,  ManifestKey::Author,     ManifestKey::Summary,
    ManifestKey::License,  ManifestKey::Game,   ManifestKey::Expansions, ManifestKey::Uses,
    ManifestKey::Provides, ManifestKey::Assets, ManifestKey::Palette,    ManifestKey::Settings,
};

static_assert(kManifestKeys.size() == kManifestRows.size());

constexpr std::array<std::string_view, 5> kReservedKeys{"requires", "conflicts", "signer", "text",
                                                        "class"};

constexpr std::array kGameRows{
    JsonKeyRow{.key = kLowestGameKey, .required = true, .firstLevel = 1}};

constexpr std::array kEntryRows{JsonKeyRow{.key = "kind", .required = true, .firstLevel = 1},
                                JsonKeyRow{.key = "name", .required = true, .firstLevel = 1}};

constexpr std::array kEntryKeys{EntryKey::Kind, EntryKey::Name};

static_assert(kEntryKeys.size() == kEntryRows.size());
static_assert(kEntryKeys.size() == kEntryKeyCount);

constexpr std::array kPaletteRows{
    JsonKeyRow{.key = "name", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "kind", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "ref", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "lender", .firstLevel = 1},
};

constexpr std::array kPaletteKeys{PaletteKey::Name, PaletteKey::Kind, PaletteKey::Reference,
                                  PaletteKey::Lender};

static_assert(kPaletteKeys.size() == kPaletteRows.size());

constexpr std::array kSettingRows{
    JsonKeyRow{.key = "name", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "scope", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "type", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "label", .firstLevel = 1},
    JsonKeyRow{.key = "min", .firstLevel = 1},
    JsonKeyRow{.key = "max", .firstLevel = 1},
    JsonKeyRow{.key = "choices", .firstLevel = 1, .emptyMark = EmptyMark::IsRefused},
    JsonKeyRow{.key = "default", .firstLevel = 1},
};

constexpr std::array kSettingKeys{
    SettingKey::Name, SettingKey::Scope, SettingKey::Type,    SettingKey::Label,
    SettingKey::Low,  SettingKey::High,  SettingKey::Choices, SettingKey::Initial,
};

static_assert(kSettingKeys.size() == kSettingRows.size());
static_assert(kSettingKeys.size() == kSettingKeyCount);

constexpr std::array kLevels{
    ApiLevelRow{.level = 1, .state = ApiLevelState::Provisional, .draft = 1}};

constexpr std::array<ApiModuleRow, 0> kModules{};

} // namespace

JsonRecordShape ManifestKeyFlyweight::manifestRecord() noexcept {
    return JsonRecordShape{
        .rows = kManifestRows, .reservedKeys = kReservedKeys, .isKnownLater = true};
}

JsonRecordShape ManifestKeyFlyweight::gameRecord() noexcept {
    return JsonRecordShape{.rows = kGameRows, .record = AddonWord::Game};
}

JsonRecordShape ManifestKeyFlyweight::entryRecord() noexcept {
    return JsonRecordShape{.rows = kEntryRows, .record = AddonWord::Provides, .isKnownLater = true};
}

JsonRecordShape ManifestKeyFlyweight::paletteRecord() noexcept {
    return JsonRecordShape{.rows = kPaletteRows, .record = AddonWord::Palette};
}

JsonRecordShape ManifestKeyFlyweight::settingRecord() noexcept {
    return JsonRecordShape{.rows = kSettingRows, .record = AddonWord::Settings};
}

ManifestKey ManifestKeyFlyweight::keyOfRow(usize row) {
    return kManifestKeys.at(row);
}

EntryKey ManifestKeyFlyweight::entryKeyOfRow(usize row) {
    return kEntryKeys.at(row);
}

PaletteKey ManifestKeyFlyweight::paletteKeyOfRow(usize row) {
    return kPaletteKeys.at(row);
}

SettingKey ManifestKeyFlyweight::settingKeyOfRow(usize row) {
    return kSettingKeys.at(row);
}

std::string_view ManifestKeyFlyweight::spelling(ManifestKey key) {
    return kManifestRows.at(static_cast<usize>(key)).key;
}

std::string_view ManifestKeyFlyweight::spelling(EntryKey key) {
    return kEntryRows.at(static_cast<usize>(key)).key;
}

std::string_view ManifestKeyFlyweight::spelling(PaletteKey key) {
    return kPaletteRows.at(static_cast<usize>(key)).key;
}

std::string_view ManifestKeyFlyweight::spelling(SettingKey key) {
    return kSettingRows.at(static_cast<usize>(key)).key;
}

std::span<const ApiLevelRow> ManifestKeyFlyweight::levels() noexcept {
    return kLevels;
}

std::span<const ApiModuleRow> ManifestKeyFlyweight::modules() noexcept {
    return kModules;
}

} // namespace gdl
