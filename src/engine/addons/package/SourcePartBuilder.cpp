#include "engine/addons/package/SourcePartBuilder.h"

#include <utility>

#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

std::optional<PackageRefusal> nameRefusal(const CheckedBytesProxy& name, usize place) {
    if (name.empty() || name.size() > PackageLimits::kLongestPartName) {
        return PackageRefusal{.code = AddonCode::IndexNameLength,
                              .place = place,
                              .values = {RefusalValue{}, RefusalValue::ofInteger(name.size())}};
    }
    const std::optional<PartNameFault> fault = laterPartNameFault(name);
    if (!fault.has_value()) {
        return std::nullopt;
    }
    const auto& [code, at] = *fault;
    PackageRefusal refusal{.code = code, .place = place + at};
    if (code == AddonCode::NameAlphabet || code == AddonCode::NameSegment) {
        refusal.values.at(1) = RefusalValue::ofInteger(at);
    }
    if (code == AddonCode::NameAlphabet) {
        refusal.values.at(2) = RefusalValue::ofInteger(name.u8At(at));
    }
    return refusal;
}

std::string charactersOf(const CheckedBytesProxy& text, const JsonText& string) {
    std::string characters;
    appendCharacters(characters, JsonTextIterator(text, string));
    return characters;
}

} // namespace

bool SourceManifest::keepsItsLimits() const {
    bool kept = manifest.keepsItsLimits() && parts.size() <= PackageLimits::kMostParts;
    for (usize index = 0; kept && index < manifest.levelPartCount; ++index) {
        kept = manifest.levelParts.at(index).part < parts.size();
    }
    return kept;
}

SourcePartBuilder::SourcePartBuilder(const CheckedBytesProxy& text) : m_text(text) {
    m_table.parts.push_back(PackagePart{.name = std::string(kManifestPartName)});
    m_parts.push_back(SourcePart{.name = std::string(kManifestPartName)});
}

std::optional<usize> SourcePartBuilder::take(JsonShapeDecorator& shape, const JsonText& entry,
                                             const JsonText& name) {
    const CheckedBytesProxy written = m_text.slice(name.place, name.length);
    if (std::optional<PackageRefusal> refusal = nameRefusal(written, name.place)) {
        shape.refuse(std::move(*refusal));
        return std::nullopt;
    }
    const std::string characters = charactersOf(m_text, name);
    const usize parts = m_table.parts.size();
    if (const std::optional<usize> earlier = m_table.indexOfPart(characters)) {
        return earlier;
    }
    if (parts == PackageLimits::kMostParts) {
        shape.refuse(PackageRefusal{.code = AddonCode::ContainerCount,
                                    .place = shape.place(),
                                    .values = {RefusalValue::ofInteger(parts + 1)}});
        return std::nullopt;
    }
    m_table.parts.push_back(PackagePart{.name = characters, .folder = partFolder(written)});
    m_parts.push_back(SourcePart{.name = characters,
                                 .entry = charactersOf(m_text, entry),
                                 .place = shape.place(),
                                 .position = SourcePosition{.rank = shape.rank()}});
    return parts;
}

void SourcePartBuilder::noteNamesOfTheText() {
    JsonTokenIterator tokens = JsonTokenIterator::overSourceText(m_text);
    while (m_alsoNamed.size() < PackageLimits::kMostFolderEntries) {
        const std::optional<JsonText> string = tokens.nextString(0);
        if (!string.has_value()) {
            return;
        }
        const CheckedBytesProxy written = m_text.slice((*string).place, (*string).length);
        if (!nameRefusal(written, (*string).place).has_value()) {
            m_alsoNamed.push_back(charactersOf(m_text, *string));
        }
    }
}

const PackagePartTable& SourcePartBuilder::table() const noexcept {
    return m_table;
}

void SourcePartBuilder::give(SourceManifest& manifest) {
    manifest.parts = std::move(m_parts);
    manifest.alsoNamed = std::move(m_alsoNamed);
}

} // namespace gdl
