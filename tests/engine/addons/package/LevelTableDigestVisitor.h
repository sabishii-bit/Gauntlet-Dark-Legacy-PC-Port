#pragma once

#include <array>
#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct LevelTables {
    std::array<JsonRecordShape, 5> records;
    std::span<const SettingTypeRow> settingTypes;
    std::span<const SettingScopeRow> settingScopes;
    std::span<const ApiModuleRow> modules;
    std::span<const PartRoleRow> roles;
    std::span<const PaletteKindRow> paletteKinds;
    std::span<const PackageKind> kinds;

    static LevelTables of(const PackageKindCatalog& catalog);
};

class LevelTableDigestVisitor {
public:
    explicit LevelTableDigestVisitor(u16 level) noexcept : m_level(level) {}

    std::string visit(const LevelTables& tables) const;

    static std::string digestOf(std::string_view text);

private:
    u16 m_level;
};

} // namespace gdl::test
