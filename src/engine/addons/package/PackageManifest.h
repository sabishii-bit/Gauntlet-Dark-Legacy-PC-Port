#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl {

using VersionNumbers = std::array<u16, 3>;

inline constexpr usize kMostExpansionWords = 8;
inline constexpr usize kMostEntryValues = 8;
inline constexpr usize kMostLevelParts = PackageLimits::kMostParts - 1;

enum class SettingScope : u8 { Room, Player };

enum class SettingType : u8 { Boolean, Integer, Choice };

struct EntryValue {
    bool given = false;
    s64 number = 0;
    JsonText text;

    bool operator==(const EntryValue& other) const = default;
};

struct ProvidedEntry {
    u8 kind = 0;
    JsonText name;
    std::array<EntryValue, kMostEntryValues> values{};

    bool operator==(const ProvidedEntry& other) const = default;
};

struct LevelKey {
    JsonText source;
    JsonText level;

    bool operator==(const LevelKey& other) const = default;
};

struct LevelPart {
    LevelKey level;
    u16 part = 0;
    u8 entry = 0;
    u8 field = 0;

    bool operator==(const LevelPart& other) const = default;
};

struct PaletteReference {
    JsonText source;
    JsonText scope;
    JsonText object;

    bool operator==(const PaletteReference& other) const = default;
};

struct PaletteEntry {
    JsonText name;
    u8 kind = 0;
    PaletteReference reference;
    std::optional<LevelKey> lender;

    bool operator==(const PaletteEntry& other) const = default;
};

struct PackageSetting {
    JsonText name;
    SettingScope scope = SettingScope::Room;
    SettingType type = SettingType::Boolean;
    std::optional<JsonText> label;
    s32 low = 0;
    s32 high = 0;
    std::array<JsonText, PackageLimits::kMostChoices> choices{};
    usize choiceCount = 0;
    s32 initial = 0;

    bool operator==(const PackageSetting& other) const = default;
};

class ManifestBytes {
public:
    ManifestBytes() = default;
    explicit ManifestBytes(std::vector<u8> bytes) noexcept;

    bool hold(const JsonText& text) const noexcept;
    std::string characters(const JsonText& text) const;

    bool operator==(const ManifestBytes& other) const = default;

private:
    std::vector<u8> m_bytes;
};

struct PackageManifest {
    ManifestBytes bytes;

    u16 format = 0;
    JsonText id;
    VersionNumbers version{};
    u16 api = 0;
    std::optional<u16> draft;

    JsonText title;
    std::optional<JsonText> author;
    std::optional<JsonText> summary;
    std::optional<JsonText> license;

    std::optional<VersionNumbers> lowestGame;
    std::array<bool, kMostExpansionWords> expansions{};
    std::array<JsonText, PackageLimits::kMostModules> modules{};
    usize moduleCount = 0;

    std::array<ProvidedEntry, PackageLimits::kMostProvidedEntries> provided{};
    usize providedCount = 0;
    std::array<LevelPart, kMostLevelParts> levelParts{};
    usize levelPartCount = 0;
    std::array<PaletteEntry, PackageLimits::kMostPaletteEntries> palette{};
    usize paletteCount = 0;
    std::array<PackageSetting, PackageLimits::kMostSettings> settings{};
    usize settingCount = 0;

    bool keepsItsLimits() const;

    bool operator==(const PackageManifest& other) const = default;
};

} // namespace gdl
