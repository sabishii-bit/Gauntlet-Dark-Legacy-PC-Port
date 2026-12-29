#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class KindEntryChain {
public:
    KindEntryChain(const CheckedBytesProxy& text, const PackageKindCatalog& kinds,
                   const KindCheckStrategy& checks, std::span<const std::string_view> expansions,
                   const PackagePartTable& parts) noexcept;

    void take(JsonShapeDecorator& shape, PackageManifest& manifest);

    std::optional<PackageRefusal> firstUnnamedPart() const;

private:
    struct OpenEntry {
        ProvidedEntry entry;
        PackageKind kind;
        KindLevel level;
        std::vector<JsonKeyRow> rows;
    };

    void takeKind(JsonShapeDecorator& shape, u16 api, OpenEntry& open) const;
    void takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                  OpenEntry& open) const;
    void takeField(JsonShapeDecorator& shape, usize index, PackageManifest& manifest,
                   OpenEntry& open);

    EntryValue readWord(JsonShapeDecorator& shape, const OpenEntry& open,
                        const KindField& field) const;
    EntryValue readPart(JsonShapeDecorator& shape, const OpenEntry& open, PartRole role);
    EntryValue readLevelMap(JsonShapeDecorator& shape, const OpenEntry& open, usize index,
                            PackageManifest& manifest);
    std::optional<LevelKey> readLevel(JsonShapeDecorator& shape, const OpenEntry& open,
                                      std::string_view field, const JsonText& written,
                                      const PackageManifest& manifest) const;

    std::optional<PackageRefusal> partFault(usize index, PackageClass packageClass,
                                            PartRole role) const;
    void judgeEntry(JsonShapeDecorator& shape, const PackageManifest& manifest,
                    const OpenEntry& open) const;
    void refuseField(JsonShapeDecorator& shape, const OpenEntry& open, const RefusalValue& key,
                     AddonWord reason) const;
    RefusalValue nameOf(const OpenEntry& open) const;

    CheckedBytesProxy m_text;
    const PackageKindCatalog& m_kinds;
    const KindCheckStrategy& m_checks;
    std::span<const std::string_view> m_expansions;
    const PackagePartTable& m_parts;
    std::array<bool, PackageLimits::kMostParts> m_named{};
};

} // namespace gdl
