#pragma once

#include <span>
#include <string_view>

#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/core/Types.h"

namespace gdl {

enum class ManifestKey : u8 {
    Format,
    Id,
    Version,
    Api,
    Draft,
    Title,
    Author,
    Summary,
    License,
    Game,
    Expansions,
    Uses,
    Provides,
    Assets,
    Palette,
    Settings
};

enum class EntryKey : u8 { Kind, Name };

inline constexpr usize kEntryKeyCount = 2;

enum class PaletteKey : u8 { Name, Kind, Reference, Lender };

enum class SettingKey : u8 { Name, Scope, Type, Label, Low, High, Choices, Initial };

inline constexpr usize kSettingKeyCount = 8;

enum class ApiLevelState : u8 { Provisional, Stable };

struct ApiLevelRow {
    u16 level = 0;
    ApiLevelState state = ApiLevelState::Provisional;
    u16 draft = 0;
};

struct ApiModuleRow {
    std::string_view name;
    u16 firstLevel = 0;
};

inline constexpr std::string_view kLowestGameKey = "min";

class ManifestKeyFlyweight {
public:
    static JsonRecordShape manifestRecord() noexcept;
    static JsonRecordShape gameRecord() noexcept;
    static JsonRecordShape entryRecord() noexcept;
    static JsonRecordShape paletteRecord() noexcept;
    static JsonRecordShape settingRecord() noexcept;

    static ManifestKey keyOfRow(usize row);
    static EntryKey entryKeyOfRow(usize row);
    static PaletteKey paletteKeyOfRow(usize row);
    static SettingKey settingKeyOfRow(usize row);
    static std::string_view spelling(ManifestKey key);
    static std::string_view spelling(EntryKey key);
    static std::string_view spelling(PaletteKey key);
    static std::string_view spelling(SettingKey key);

    static std::span<const ApiLevelRow> levels() noexcept;
    static std::span<const ApiModuleRow> modules() noexcept;
};

} // namespace gdl
