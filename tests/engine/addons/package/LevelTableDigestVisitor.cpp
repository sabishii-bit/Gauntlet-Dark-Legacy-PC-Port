#include "engine/addons/package/LevelTableDigestVisitor.h"

#include <format>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/KindTablePinVisitor.h"
#include "engine/io/Sha256.h"

namespace gdl::test {

LevelTables LevelTables::of(const PackageKindCatalog& catalog) {
    return {.records = {ManifestKeyFlyweight::manifestRecord(), ManifestKeyFlyweight::gameRecord(),
                        ManifestKeyFlyweight::entryRecord(), ManifestKeyFlyweight::paletteRecord(),
                        ManifestKeyFlyweight::settingRecord()},
            .modules = ManifestKeyFlyweight::modules(),
            .roles = catalog.roles(),
            .paletteKinds = catalog.paletteKinds(),
            .kinds = catalog.all()};
}

std::string LevelTableDigestVisitor::visit(const LevelTables& tables) const {
    std::string text = std::format("level {}\n", m_level);
    for (const JsonRecordShape& record : tables.records) {
        for (const JsonKeyRow& row : record.rows) {
            if (row.firstLevel <= m_level) {
                text += std::format("key {}/{} {} since={} empty={}{}\n",
                                    AddonCodeFlyweight::spelling(record.record), row.key,
                                    row.required ? "required" : "optional", row.firstLevel,
                                    KindTablePinVisitor::spelling(row.emptyMark),
                                    row.isMap ? " map" : "");
            }
        }
    }
    KindTablePinVisitor kinds(m_level);
    kinds.visitKinds(tables.kinds);
    kinds.visitRoles(tables.roles);
    kinds.visitPaletteKinds(tables.paletteKinds);
    text += kinds.text();
    for (const ApiModuleRow& row : tables.modules) {
        if (row.firstLevel <= m_level) {
            text += std::format("module {} since={}\n", row.name, row.firstLevel);
        }
    }
    return text;
}

std::string LevelTableDigestVisitor::digestOf(std::string_view text) {
    Sha256 hash;
    hash.update(std::vector<u8>(text.begin(), text.end()));
    return hash.hex();
}

} // namespace gdl::test
