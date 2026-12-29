#pragma once

#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl::test {

class KindTablePinVisitor {
public:
    explicit KindTablePinVisitor(u16 level) noexcept : m_level(level) {}

    void visitRoles(std::span<const PartRoleRow> roles);
    void visitPaletteKinds(std::span<const PaletteKindRow> paletteKinds);
    void visitKinds(std::span<const PackageKind> kinds);

    const std::string& text() const noexcept;

    static std::string_view spelling(EmptyMark mark);

private:
    void visitKind(const PackageKind& kind, const KindLevel& level);
    void visitFields(std::span<const KindField> fields, const std::string& path);

    u16 m_level;
    std::string m_text;
};

} // namespace gdl::test
