#include "engine/addons/package/ManifestBuilder.h"

#include <string>
#include <utility>
#include <vector>

#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/ManifestHeadBuilder.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PaletteBuilder.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/io/checked/BoundedBufferFactory.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

PackageRefusal inTheManifest(PackageRefusal refusal) {
    refusal.stage = IntakeStage::S3;
    if (refusal.part.empty()) {
        refusal.part = std::string(kManifestPartName);
    }
    return refusal;
}

void takeEntries(JsonShapeDecorator& shape, KindEntryChain& entries, PackageManifest& manifest) {
    if (!shape.beginList()) {
        return;
    }
    CountFault count{.list = ManifestKeyFlyweight::spelling(ManifestKey::Provides),
                     .opening = shape.place(),
                     .most = manifest.provided.size()};
    const usize list = shape.depth();
    while (shape.nextElement()) {
        ++count.found;
        if (count.found > count.most) {
            refuseCount(shape, count);
            return;
        }
        entries.take(shape, manifest);
        shape.passOver(list);
    }
    if (count.found == 0) {
        refuseCount(shape, count);
    }
}

} // namespace

ManifestBuilder::ManifestBuilder(const ManifestRuleSet& rules, u16 headerFormat,
                                 const PackagePartTable& parts) noexcept
    : m_rules(rules), m_headerFormat(headerFormat), m_parts(parts) {}

std::optional<PackageRefusal> ManifestBuilder::build(const CheckedBytesProxy& text,
                                                     PackageManifest& manifest) const {
    std::optional<u64> askedBytes;
    return build(text, manifest, askedBytes);
}

std::optional<PackageRefusal> ManifestBuilder::build(const CheckedBytesProxy& text,
                                                     PackageManifest& manifest,
                                                     std::optional<u64>& askedBytes) const {
    askedBytes = text.size();
    std::optional<std::vector<u8>> bytes =
        boundedBuffer(text.size(), sizeof(u8), PackageLimits::kMostManifestBytes);
    askedBytes = std::nullopt;
    if (!bytes.has_value()) {
        return inTheManifest(PackageRefusal{.code = AddonCode::ManifestTooLarge,
                                            .values = {RefusalValue::ofInteger(text.size())}});
    }
    text.appendTo(*bytes, 0, text.size());
    PackageManifest built;
    built.bytes = ManifestBytes(std::move(*bytes));
    JsonShapeDecorator shape = JsonShapeDecorator::overPackageText(text);
    KindEntryChain entries(text, m_rules.kinds, m_rules.checks, m_rules.expansions, m_parts);
    takeMembers(text, shape, entries, built);
    shape.endDocument();
    const std::optional<PackageRefusal>& refused = shape.refusal();
    if (refused.has_value()) {
        return inTheManifest(*refused);
    }
    if (const std::optional<PackageRefusal> unnamed = entries.firstUnnamedPart()) {
        return inTheManifest(*unnamed);
    }
    manifest = std::move(built);
    return std::nullopt;
}

SourceFindings ManifestBuilder::buildFromSource(const CheckedBytesProxy& text,
                                                SourceManifest& manifest,
                                                std::optional<u64>& askedBytes) const {
    askedBytes = text.size();
    std::optional<std::vector<u8>> bytes =
        boundedBuffer(text.size(), sizeof(u8), PackageLimits::kMostManifestSourceBytes);
    askedBytes = std::nullopt;
    if (!bytes.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    text.appendTo(*bytes, 0, text.size());
    manifest = SourceManifest{};
    manifest.manifest.bytes = ManifestBytes(std::move(*bytes));
    JsonShapeDecorator shape = JsonShapeDecorator::overSourceText(text);
    KindEntryChain entries(text, m_rules.kinds, m_rules.checks, m_rules.expansions, m_parts);
    takeMembers(text, shape, entries, manifest.manifest);
    shape.endDocument();
    SourceFindings findings = shape.takeFindings();
    if (!findings.refusals.empty()) {
        entries.noteNamesOfTheText();
    }
    entries.giveSourceParts(manifest);
    for (PackageRefusal& refusal : findings.refusals) {
        refusal = inTheManifest(std::move(refusal));
    }
    return findings;
}

void ManifestBuilder::takeMembers(const CheckedBytesProxy& text, JsonShapeDecorator& shape,
                                  KindEntryChain& entries, PackageManifest& manifest) const {
    const ManifestFieldBuilder fields(text, m_rules.game, m_rules.expansions, m_rules.modules);
    const PaletteBuilder palette(text, m_rules.kinds.paletteKinds(), m_rules.expansions);
    const SettingsBuilder settings(text);
    ManifestHeadBuilder(text, m_headerFormat, m_rules.levels).build(shape, manifest);
    const usize record = shape.depth();
    while (const std::optional<usize> member = shape.nextMember()) {
        const ManifestKey key = ManifestKeyFlyweight::keyOfRow(*member);
        switch (key) {
        case ManifestKey::Provides: takeEntries(shape, entries, manifest); break;
        case ManifestKey::Palette: palette.build(shape, manifest); break;
        case ManifestKey::Settings: settings.build(shape, manifest); break;
        default:
            if (!fields.take(key, shape, manifest)) {
                throw CheckedAccessError(AccessFault::Range);
            }
        }
        shape.passOver(record);
    }
}

} // namespace gdl
