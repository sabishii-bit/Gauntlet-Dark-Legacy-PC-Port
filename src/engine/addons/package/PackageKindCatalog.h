#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl {

const KindField& fieldAt(std::span<const KindField> fields, usize index);
std::optional<KindLevel> rowOfLevel(const PackageKind& kind, u16 level);

class PackageKindCatalog {
public:
    PackageKindCatalog(u16 highestLevel, std::span<const PartRoleRow> roles,
                       std::span<const PaletteKindRow> paletteKinds) noexcept;

    bool add(const PackageKind& kind);

    std::span<const PackageKind> all() const noexcept;
    const PackageKind& kind(usize index) const;
    std::optional<usize> indexOfName(std::string_view name) const;
    std::optional<usize> indexOfNumber(u8 number) const;

    u16 highestLevel() const noexcept;
    std::span<const PartRoleRow> roles() const noexcept;
    std::span<const PaletteKindRow> paletteKinds() const noexcept;

private:
    u16 m_highestLevel;
    std::span<const PartRoleRow> m_roles;
    std::span<const PaletteKindRow> m_paletteKinds;
    std::vector<PackageKind> m_kinds;
};

} // namespace gdl
