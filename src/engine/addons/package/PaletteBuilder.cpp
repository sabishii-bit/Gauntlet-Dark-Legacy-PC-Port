#include "engine/addons/package/PaletteBuilder.h"

#include <array>
#include <optional>

#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/ReferenceRuleChain.h"

namespace gdl {

namespace {

constexpr std::array kLenderSources{kBaseSource};

PackageRefusal lenderRefusal(usize place, const RefusalValue& name, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::PaletteLender,
                          .place = place,
                          .values = {name, RefusalValue::ofWord(reason)}};
}

PackageRefusal referenceRefusal(usize place, const RefusalValue& name, usize at) {
    return PackageRefusal{.code = AddonCode::PaletteRef,
                          .place = place,
                          .values = {name, RefusalValue::ofInteger(at)}};
}

} // namespace

PaletteBuilder::PaletteBuilder(const CheckedBytesProxy& text, std::span<const PaletteKindRow> kinds,
                               std::span<const std::string_view> expansions) noexcept
    : m_text(text), m_kinds(kinds), m_expansions(expansions) {}

void PaletteBuilder::build(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (!shape.beginList()) {
        return;
    }
    const usize opening = shape.place();
    while (shape.nextElement()) {
        if (manifest.paletteCount == manifest.palette.size()) {
            refuseCount(shape,
                        CountFault{.list = ManifestKeyFlyweight::spelling(ManifestKey::Palette),
                                   .opening = opening,
                                   .found = manifest.paletteCount + 1,
                                   .most = manifest.palette.size()});
            return;
        }
        const PaletteEntry entry = readEntry(shape, manifest);
        if (shape.refusal().has_value()) {
            return;
        }
        manifest.palette.at(manifest.paletteCount) = entry;
        ++manifest.paletteCount;
    }
}

PaletteEntry PaletteBuilder::readEntry(JsonShapeDecorator& shape,
                                       const PackageManifest& manifest) const {
    OpenEntry open;
    shape.beginRecord(ManifestKeyFlyweight::paletteRecord());
    while (const std::optional<usize> member = shape.nextMember()) {
        switch (ManifestKeyFlyweight::paletteKeyOfRow(*member)) {
        case PaletteKey::Name: takeName(shape, manifest, open.entry); break;
        case PaletteKey::Kind: takeKind(shape, manifest.api, open); break;
        case PaletteKey::Reference: takeReference(shape, manifest, open); break;
        case PaletteKey::Lender: takeLender(shape, open); break;
        }
    }
    if (open.kind.lender == LenderRule::Required && !open.entry.lender.has_value()) {
        shape.refuse(lenderRefusal(shape.place(), nameOf(open.entry), AddonWord::Missing));
    }
    return open.entry;
}

void PaletteBuilder::takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                              PaletteEntry& entry) const {
    const std::string_view list = ManifestKeyFlyweight::spelling(ManifestKey::Palette);
    const std::optional<JsonText> name = readName(shape, m_text, list, manifest.paletteCount);
    if (!name.has_value()) {
        return;
    }
    const JsonTextIterator characters(m_text, *name);
    for (usize index = 0; index < manifest.paletteCount; ++index) {
        if (isSame(characters, JsonTextIterator(m_text, manifest.palette.at(index).name))) {
            refuseDuplicateName(shape, list, characters);
            return;
        }
    }
    entry.name = *name;
}

void PaletteBuilder::takeKind(JsonShapeDecorator& shape, u16 level, OpenEntry& open) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    const JsonTextIterator characters(m_text, *word);
    u8 index = 0;
    for (const PaletteKindRow& row : m_kinds) {
        if (row.firstLevel <= level && spells(characters, row.name)) {
            open.entry.kind = index;
            open.kind = row;
            return;
        }
        ++index;
    }
    shape.refuse(PackageRefusal{
        .code = AddonCode::PaletteKind, .place = shape.place(), .values = {nameOf(open.entry)}});
}

void PaletteBuilder::takeReference(JsonShapeDecorator& shape, const PackageManifest& manifest,
                                   OpenEntry& open) const {
    const std::optional<JsonText> text = shape.readString();
    if (!text.has_value()) {
        return;
    }
    const PaletteReferenceRuling ruling = judgePaletteReference(
        m_text, *text, open.kind.scopes,
        ReferenceSources{.expansions = m_expansions, .declared = manifest.expansions});
    if (!ruling.fault.has_value()) {
        open.entry.reference = ruling.reference;
        return;
    }
    const RefusalValue name = nameOf(open.entry);
    if ((*ruling.fault).rule == ReferenceRule::Expansion) {
        shape.refuse(PackageRefusal{
            .code = AddonCode::ExpansionUndeclared,
            .place = shape.place(),
            .values = {name, quotedText(JsonTextIterator(m_text, ruling.reference.source))}});
        return;
    }
    shape.refuse(referenceRefusal(shape.place(), name, (*ruling.fault).at));
}

void PaletteBuilder::takeLender(JsonShapeDecorator& shape, OpenEntry& open) const {
    if (open.kind.lender == LenderRule::Refused) {
        shape.refuse(lenderRefusal(shape.place(), nameOf(open.entry), AddonWord::Refused));
        return;
    }
    const std::optional<JsonText> text = shape.readString();
    if (!text.has_value()) {
        return;
    }
    const LevelKeyRuling ruling =
        judgeLevelKey(m_text, *text, kLenderSources, ReferenceSources{.expansions = m_expansions});
    if (ruling.fault.has_value()) {
        shape.refuse(referenceRefusal(shape.place(), nameOf(open.entry), (*ruling.fault).at));
        return;
    }
    open.entry.lender = ruling.key;
}

RefusalValue PaletteBuilder::nameOf(const PaletteEntry& entry) const {
    return quotedText(JsonTextIterator(m_text, entry.name));
}

} // namespace gdl
