#include "engine/addons/package/ManifestHeadBuilder.h"

#include <limits>

#include "engine/addons/package/NameRuleChain.h"

namespace gdl {

namespace {

constexpr s64 kHighestNumber = std::numeric_limits<u16>::max();

RefusalValue numberValue(s64 number) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = number};
}

u16 highestLevel(std::span<const ApiLevelRow> levels) {
    u16 highest = 0;
    for (const ApiLevelRow& row : levels) {
        highest = row.level > highest ? row.level : highest;
    }
    return highest;
}

std::optional<ApiLevelRow> rowOfLevel(std::span<const ApiLevelRow> levels, s64 level) {
    for (const ApiLevelRow& row : levels) {
        if (row.level == level) {
            return row;
        }
    }
    return std::nullopt;
}

bool acceptsDraft(const ApiLevelRow& level, const std::optional<s64>& draft) {
    return draft.has_value() ? *draft == level.draft : level.state == ApiLevelState::Stable;
}

void takeDraft(const ApiLevelRow& level, JsonShapeDecorator& shape, PackageManifest& manifest) {
    usize place = shape.place();
    std::optional<s64> draft;
    if (shape.nextMemberIs(ManifestKeyFlyweight::spelling(ManifestKey::Draft)) &&
        shape.nextMember().has_value()) {
        draft = shape.readInteger();
        place = shape.place();
    }
    if (shape.refusal().has_value()) {
        return;
    }
    if (!acceptsDraft(level, draft)) {
        shape.refuse(
            PackageRefusal{.code = AddonCode::ApiDraft,
                           .place = place,
                           .values = {numberValue(level.level),
                                      draft.has_value() ? numberValue(*draft) : RefusalValue{},
                                      numberValue(level.draft)}});
        return;
    }
    if (draft.has_value()) {
        manifest.draft = level.draft;
    }
}

} // namespace

std::optional<PlacedVersion> readVersion(JsonShapeDecorator& shape, std::string_view key) {
    if (!shape.beginList()) {
        return std::nullopt;
    }
    const PackageRefusal fault{.code = AddonCode::ManifestVersion,
                               .place = shape.place(),
                               .values = {RefusalValue::ofText(key)}};
    PlacedVersion version{.place = shape.place()};
    usize count = 0;
    while (count < version.numbers.size() && shape.nextElement()) {
        const std::optional<s64> number = shape.readInteger();
        if (!number.has_value()) {
            return std::nullopt;
        }
        if (*number < 0 || *number > kHighestNumber) {
            shape.refuse(fault);
            return std::nullopt;
        }
        version.numbers.at(count) = static_cast<u16>(*number);
        ++count;
    }
    if (count < version.numbers.size() || shape.nextElement()) {
        shape.refuse(fault);
    }
    if (shape.refusal().has_value()) {
        return std::nullopt;
    }
    return version;
}

ManifestHeadBuilder::ManifestHeadBuilder(const CheckedBytesProxy& text, u16 headerFormat,
                                         std::span<const ApiLevelRow> levels) noexcept
    : m_text(text), m_headerFormat(headerFormat), m_levels(levels) {}

void ManifestHeadBuilder::build(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    shape.beginRecord(ManifestKeyFlyweight::manifestRecord());
    const usize record = shape.depth();
    while (const std::optional<usize> member = shape.nextMember()) {
        const ManifestKey key = ManifestKeyFlyweight::keyOfRow(*member);
        if (key < ManifestKey::Api) {
            take(key, shape, manifest);
            shape.passOver(record);
            continue;
        }
        if (key == ManifestKey::Api) {
            takeLevel(shape, manifest);
            return;
        }
        break;
    }
    shape.giveUp();
}

void ManifestHeadBuilder::take(ManifestKey key, JsonShapeDecorator& shape,
                               PackageManifest& manifest) const {
    switch (key) {
    case ManifestKey::Format: takeFormat(shape, manifest); return;
    case ManifestKey::Id: takeId(shape, manifest); return;
    default: takeVersion(shape, manifest); return;
    }
}

void ManifestHeadBuilder::takeFormat(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    const std::optional<s64> format = shape.readInteger();
    if (!format.has_value()) {
        return;
    }
    if (*format != m_headerFormat) {
        shape.refuse(PackageRefusal{.code = AddonCode::ManifestFormat,
                                    .place = shape.place(),
                                    .values = {numberValue(*format)}});
        return;
    }
    manifest.format = m_headerFormat;
}

void ManifestHeadBuilder::takeId(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    const std::optional<JsonText> id = shape.readString();
    if (!id.has_value()) {
        return;
    }
    const WrittenText written(m_text.slice((*id).place, (*id).length), (*id).characters);
    if (const std::optional<AddonWord> fault = addonIdFault(written)) {
        shape.refuse(PackageRefusal{.code = AddonCode::ManifestId,
                                    .place = shape.place(),
                                    .values = {RefusalValue::ofWord(*fault)}});
        return;
    }
    manifest.id = *id;
}

void ManifestHeadBuilder::takeVersion(JsonShapeDecorator& shape, PackageManifest& manifest) {
    if (const std::optional<PlacedVersion> version =
            readVersion(shape, ManifestKeyFlyweight::spelling(ManifestKey::Version))) {
        manifest.version = (*version).numbers;
    }
}

void ManifestHeadBuilder::takeLevel(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (const std::optional<ApiLevelRow> level = declaredLevel(shape)) {
        manifest.api = (*level).level;
        takeDraft(*level, shape, manifest);
        if (!shape.refusal().has_value()) {
            shape.declareLevel((*level).level);
            return;
        }
    }
    shape.giveUp();
}

std::optional<ApiLevelRow> ManifestHeadBuilder::declaredLevel(JsonShapeDecorator& shape) const {
    const std::optional<s64> declared = shape.readInteger();
    if (!declared.has_value()) {
        return std::nullopt;
    }
    if (*declared < 1 || *declared > kHighestNumber) {
        shape.refuse(PackageRefusal{.code = AddonCode::ApiUnknown,
                                    .place = shape.place(),
                                    .values = {numberValue(*declared)}});
        return std::nullopt;
    }
    const std::optional<ApiLevelRow> level = rowOfLevel(m_levels, *declared);
    if (!level.has_value()) {
        shape.refuse(PackageRefusal{
            .code = AddonCode::ApiNewer,
            .place = shape.place(),
            .values = {numberValue(*declared), numberValue(highestLevel(m_levels))}});
    }
    return level;
}

} // namespace gdl
