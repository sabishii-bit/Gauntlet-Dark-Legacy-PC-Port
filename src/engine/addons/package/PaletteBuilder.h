#pragma once

#include <span>
#include <string_view>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class PaletteBuilder {
public:
    PaletteBuilder(const CheckedBytesProxy& text, std::span<const PaletteKindRow> kinds,
                   std::span<const std::string_view> expansions) noexcept;

    void build(JsonShapeDecorator& shape, PackageManifest& manifest) const;

private:
    struct OpenEntry {
        PaletteEntry entry;
        PaletteKindRow kind;
    };

    PaletteEntry readEntry(JsonShapeDecorator& shape, const PackageManifest& manifest) const;
    void takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                  PaletteEntry& entry) const;
    void takeKind(JsonShapeDecorator& shape, u16 level, OpenEntry& open) const;
    void takeReference(JsonShapeDecorator& shape, const PackageManifest& manifest,
                       OpenEntry& open) const;
    void takeLender(JsonShapeDecorator& shape, OpenEntry& open) const;
    RefusalValue nameOf(const PaletteEntry& entry) const;

    CheckedBytesProxy m_text;
    std::span<const PaletteKindRow> m_kinds;
    std::span<const std::string_view> m_expansions;
};

} // namespace gdl
