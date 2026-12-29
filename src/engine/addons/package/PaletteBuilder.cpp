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
    const usize list = shape.depth();
    CountFault count{.list = ManifestKeyFlyweight::spelling(ManifestKey::Palette),
                     .opening = shape.place(),
                     .most = manifest.palette.size()};
    std::vector<JsonText> names;
    while (shape.nextElement()) {
        ++count.found;
        if (count.found > count.most) {
            refuseCount(shape, count);
            return;
        }
        takeEntry(shape, names, manifest);
        shape.passOver(list);
    }
}

void PaletteBuilder::takeEntry(JsonShapeDecorator& shape, std::vector<JsonText>& names,
                               PackageManifest& manifest) const {
    const usize refusals = shape.refusalCount();
    OpenEntry open;
    shape.beginRecord(ManifestKeyFlyweight::paletteRecord());
    const usize record = shape.depth();
    while (const std::optional<usize> member = shape.nextMember()) {
        const PaletteKey key = ManifestKeyFlyweight::paletteKeyOfRow(*member);
        if (key > PaletteKey::Kind && !open.kindIsKnown) {
            continue;
        }
        switch (key) {
        case PaletteKey::Name: takeName(shape, names, open.entry); break;
        case PaletteKey::Kind: takeKind(shape, manifest.api, open); break;
        case PaletteKey::Reference: takeReference(shape, manifest, open); break;
        case PaletteKey::Lender: takeLender(shape, open); break;
        }
        shape.passOver(record);
    }
    if (open.kind.lender == LenderRule::Required && !open.lenderIsGiven) {
        shape.refuse(lenderRefusal(shape.place(), nameOf(open.entry), AddonWord::Missing));
    }
    if (shape.refusalCount() == refusals) {
        manifest.palette.at(manifest.paletteCount) = open.entry;
        ++manifest.paletteCount;
    }
}

void PaletteBuilder::takeName(JsonShapeDecorator& shape, std::vector<JsonText>& names,
                              PaletteEntry& entry) const {
    if (const std::optional<JsonText> name = readNewName(
            shape, m_text, ManifestKeyFlyweight::spelling(ManifestKey::Palette), names)) {
        entry.name = *name;
    }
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
            open.kindIsKnown = true;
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
    open.lenderIsGiven = true;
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
    return nameValue(m_text, entry.name);
}

} // namespace gdl
