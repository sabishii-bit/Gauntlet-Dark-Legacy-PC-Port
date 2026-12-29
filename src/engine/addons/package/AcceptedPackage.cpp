#include "engine/addons/package/AcceptedPackage.h"

#include <array>
#include <utility>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr usize kIndexBytesBesideAName = sizeof(u8) + sizeof(u32);

struct PartNamings {
    std::array<usize, PackageLimits::kMostParts> counts{};
    bool insideTheTable = true;
};

void takeNaming(PartNamings& namings, s64 part, usize partCount) {
    if (part <= 0 || std::cmp_greater_equal(part, partCount)) {
        namings.insideTheTable = false;
        return;
    }
    ++namings.counts.at(static_cast<usize>(part));
}

bool eachOnce(const PartNamings& namings, usize partCount) {
    bool once = namings.insideTheTable;
    for (usize part = 1; part < partCount; ++part) {
        once = once && namings.counts.at(part) == 1;
    }
    return once;
}

bool fillTheFile(const PackagePartTable& table, u64 fileBytes) {
    if (table.parts.empty() || table.parts.size() > PackageLimits::kMostParts ||
        table.parts.at(0).name != kManifestPartName) {
        return false;
    }
    u64 end = PackageLimits::kHeaderBytes;
    for (const PackagePart& part : table.parts) {
        end += kIndexBytesBesideAName + part.name.size();
    }
    for (const PackagePart& part : table.parts) {
        if (part.place != end || part.bytes == 0) {
            return false;
        }
        end += part.bytes;
    }
    return end == fileBytes;
}

bool coversTheFile(const PackageChunkTable& table, u64 fileBytes) {
    const u64 chunks = (fileBytes + PackageLimits::kChunkBytes - 1) / PackageLimits::kChunkBytes;
    return chunks <= PackageLimits::kMostChunks &&
           table.hashes.size() == chunks * PackageLimits::kHashBytes;
}

bool nameEachPartOnce(const PackageManifest& manifest, const PackagePartTable& table,
                      const PackageKindCatalog& kinds) {
    const usize partCount = table.parts.size();
    PartNamings namings;
    for (usize index = 0; index < manifest.providedCount; ++index) {
        const ProvidedEntry& entry = manifest.provided.at(index);
        const std::optional<usize> row = kinds.indexOfNumber(entry.kind);
        if (!row.has_value()) {
            return false;
        }
        usize place = 0;
        for (const KindField& field : kinds.kind(*row).fields) {
            const EntryValue& value = entry.values.at(place);
            if (field.form == KindFieldForm::Part && value.given) {
                takeNaming(namings, value.number, partCount);
            }
            ++place;
        }
    }
    for (usize index = 0; index < manifest.levelPartCount; ++index) {
        takeNaming(namings, manifest.levelParts.at(index).part, partCount);
    }
    return eachOnce(namings, partCount);
}

bool followFromOpenKinds(const PackageFacts& facts, const PackageKindCatalog& kinds) {
    PackageFacts greatest;
    for (const PackageKind& kind : kinds.all()) {
        const u64 bit = u64{1} << kind.number;
        if ((facts.kinds & bit) == 0) {
            continue;
        }
        if (!kind.shipped) {
            return false;
        }
        greatest.kinds |= bit;
        if (kind.packageClass == PackageClass::Shared) {
            greatest.packageClass = PackageClass::Shared;
        }
        if (kind.saveEffect > greatest.saveEffect) {
            greatest.saveEffect = kind.saveEffect;
        }
    }
    return facts.kinds != 0 && facts.kinds == greatest.kinds &&
           facts.packageClass == greatest.packageClass && facts.saveEffect <= greatest.saveEffect;
}

bool holdTheDefinitionsOfTheDepth(const AcceptedPackage& package, IntakeDepth depth) {
    const usize named = package.parts.parts.size() - 1;
    if (depth == IntakeDepth::Manifest) {
        return package.definitions.empty() && package.facts.saveEffectIsUpperBound == (named != 0);
    }
    usize part = 0;
    bool inOrder = true;
    for (const PackageDefinition& definition : package.definitions) {
        ++part;
        inOrder = inOrder && definition.part == part;
    }
    return inOrder && part == named && !package.facts.saveEffectIsUpperBound;
}

} // namespace

bool AcceptedPackage::keepsItsPromises(const PackageKindCatalog& kinds, u64 fileBytes,
                                       IntakeDepth depth,
                                       const std::optional<PackageId>& expectedId) const {
    return fillTheFile(parts, fileBytes) && coversTheFile(identity.chunkTable, fileBytes) &&
           manifest.keepsItsLimits() && nameEachPartOnce(manifest, parts, kinds) &&
           followFromOpenKinds(facts, kinds) && holdTheDefinitionsOfTheDepth(*this, depth) &&
           intakeRevision > 0 && (!expectedId.has_value() || identity.id == *expectedId);
}

} // namespace gdl
