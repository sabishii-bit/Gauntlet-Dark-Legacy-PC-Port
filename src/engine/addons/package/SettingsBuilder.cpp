#include "engine/addons/package/SettingsBuilder.h"

#include <limits>
#include <string_view>

#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr s64 kLowestNumber = std::numeric_limits<s32>::min();
constexpr s64 kHighestNumber = std::numeric_limits<s32>::max();

constexpr std::array kBooleanNeeds{SettingKey::Initial};
constexpr std::array kIntegerNeeds{SettingKey::Low, SettingKey::High, SettingKey::Initial};
constexpr std::array kChoiceNeeds{SettingKey::Choices, SettingKey::Initial};

struct SettingTypeRow {
    std::string_view word;
    SettingType type = SettingType::Boolean;
    std::span<const SettingKey> needs;
};

constexpr std::array kTypes{
    SettingTypeRow{.word = "boolean", .type = SettingType::Boolean, .needs = kBooleanNeeds},
    SettingTypeRow{.word = "integer", .type = SettingType::Integer, .needs = kIntegerNeeds},
    SettingTypeRow{.word = "choice", .type = SettingType::Choice, .needs = kChoiceNeeds},
};

struct SettingScopeRow {
    std::string_view word;
    SettingScope scope = SettingScope::Room;
};

constexpr std::array kScopes{
    SettingScopeRow{.word = "room", .scope = SettingScope::Room},
    SettingScopeRow{.word = "player", .scope = SettingScope::Player},
};

usize placeOf(SettingKey key) {
    return static_cast<usize>(key);
}

bool belongsToEveryType(SettingKey key) {
    return key < SettingKey::Low;
}

usize countOfTheRoom(const PackageManifest& manifest) {
    usize count = 0;
    for (usize index = 0; index < manifest.settingCount; ++index) {
        count += manifest.settings.at(index).scope == SettingScope::Room ? 1 : 0;
    }
    return count;
}

} // namespace

SettingsBuilder::SettingsBuilder(const CheckedBytesProxy& text) noexcept : m_text(text) {}

void SettingsBuilder::build(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (!shape.beginList()) {
        return;
    }
    const usize opening = shape.place();
    while (shape.nextElement()) {
        if (manifest.settingCount == manifest.settings.size()) {
            refuseCount(shape,
                        CountFault{.list = ManifestKeyFlyweight::spelling(ManifestKey::Settings),
                                   .opening = opening,
                                   .found = manifest.settingCount + 1,
                                   .most = manifest.settings.size()});
            return;
        }
        const PackageSetting setting = readSetting(shape, manifest, opening);
        if (shape.refusal().has_value()) {
            return;
        }
        manifest.settings.at(manifest.settingCount) = setting;
        ++manifest.settingCount;
    }
}

PackageSetting SettingsBuilder::readSetting(JsonShapeDecorator& shape,
                                            const PackageManifest& manifest, usize opening) const {
    OpenSetting open;
    shape.beginRecord(ManifestKeyFlyweight::settingRecord());
    while (const std::optional<usize> member = shape.nextMember()) {
        const SettingKey key = ManifestKeyFlyweight::settingKeyOfRow(*member);
        judgeKey(key, shape, open);
        switch (key) {
        case SettingKey::Name: takeName(shape, manifest, open.setting); break;
        case SettingKey::Scope: takeScope(shape, manifest, opening, open.setting); break;
        case SettingKey::Type: takeType(shape, open); break;
        default: takeDetail(key, shape, open.setting); break;
        }
        open.given.at(placeOf(key)) = true;
    }
    if (const std::optional<SettingKey> lacking = firstLacking(open, std::nullopt)) {
        refuseField(shape, open.setting, *lacking);
    }
    return open.setting;
}

std::optional<SettingKey> SettingsBuilder::firstLacking(const OpenSetting& open,
                                                        std::optional<SettingKey> end) {
    for (const SettingKey needed : open.needs) {
        const bool isDue = !end.has_value() || needed < *end;
        if (isDue && !open.given.at(placeOf(needed))) {
            return needed;
        }
    }
    return std::nullopt;
}

void SettingsBuilder::judgeKey(SettingKey key, JsonShapeDecorator& shape,
                               const OpenSetting& open) const {
    bool belongs = belongsToEveryType(key);
    for (const SettingKey needed : open.needs) {
        belongs = belongs || needed == key;
    }
    if (!belongs) {
        refuseField(shape, open.setting, key);
        return;
    }
    if (const std::optional<SettingKey> lacking = firstLacking(open, key)) {
        refuseField(shape, open.setting, *lacking);
    }
}

void SettingsBuilder::takeDetail(SettingKey key, JsonShapeDecorator& shape,
                                 PackageSetting& setting) const {
    switch (key) {
    case SettingKey::Label:
        setting.label = readText(shape, m_text, ManifestKeyFlyweight::spelling(key),
                                 PackageLimits::kLongestLabel);
        return;
    case SettingKey::Low:
        if (const std::optional<s32> low = readNumber(shape, setting)) {
            setting.low = *low;
        }
        return;
    case SettingKey::High: takeHigh(shape, setting); return;
    case SettingKey::Choices: takeChoices(shape, setting); return;
    case SettingKey::Initial: takeInitial(shape, setting); return;
    default: return;
    }
}

void SettingsBuilder::takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                               PackageSetting& setting) const {
    const std::string_view list = ManifestKeyFlyweight::spelling(ManifestKey::Settings);
    const std::optional<JsonText> name = readName(shape, m_text, list, manifest.settingCount);
    if (!name.has_value()) {
        return;
    }
    const JsonTextIterator characters(m_text, *name);
    for (usize index = 0; index < manifest.settingCount; ++index) {
        if (isSame(characters, JsonTextIterator(m_text, manifest.settings.at(index).name))) {
            refuseDuplicateName(shape, list, characters);
            return;
        }
    }
    setting.name = *name;
}

void SettingsBuilder::takeScope(JsonShapeDecorator& shape, const PackageManifest& manifest,
                                usize opening, PackageSetting& setting) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    for (const SettingScopeRow& row : kScopes) {
        if (!spells(JsonTextIterator(m_text, *word), row.word)) {
            continue;
        }
        setting.scope = row.scope;
        if (row.scope == SettingScope::Room &&
            countOfTheRoom(manifest) == PackageLimits::kMostRoomSettings) {
            shape.refuse(PackageRefusal{
                .code = AddonCode::SettingRoomCount,
                .place = opening,
                .values = {RefusalValue::ofInteger(PackageLimits::kMostRoomSettings + 1)}});
        }
        return;
    }
    refuseField(shape, setting, SettingKey::Scope);
}

void SettingsBuilder::takeType(JsonShapeDecorator& shape, OpenSetting& open) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    for (const SettingTypeRow& row : kTypes) {
        if (spells(JsonTextIterator(m_text, *word), row.word)) {
            open.setting.type = row.type;
            open.needs = row.needs;
            return;
        }
    }
    refuseField(shape, open.setting, SettingKey::Type);
}

void SettingsBuilder::takeHigh(JsonShapeDecorator& shape, PackageSetting& setting) const {
    const std::optional<s32> high = readNumber(shape, setting);
    if (!high.has_value()) {
        return;
    }
    if (*high < setting.low) {
        refuseBounds(shape, setting, AddonWord::Order);
        return;
    }
    setting.high = *high;
}

void SettingsBuilder::takeChoices(JsonShapeDecorator& shape, PackageSetting& setting) const {
    if (!shape.beginList()) {
        return;
    }
    const usize opening = shape.place();
    while (shape.nextElement()) {
        if (setting.choiceCount == setting.choices.size()) {
            refuseChoices(shape, setting, opening, AddonWord::Count);
            return;
        }
        const std::optional<JsonText> choice =
            readName(shape, m_text, ManifestKeyFlyweight::spelling(SettingKey::Choices),
                     setting.choiceCount);
        if (!choice.has_value()) {
            return;
        }
        if (placeOfChoice(setting, *choice).has_value()) {
            refuseChoices(shape, setting, shape.place(), AddonWord::Repeat);
            return;
        }
        setting.choices.at(setting.choiceCount) = *choice;
        ++setting.choiceCount;
    }
    if (setting.choiceCount < PackageLimits::kFewestChoices) {
        refuseChoices(shape, setting, opening, AddonWord::Count);
    }
}

void SettingsBuilder::takeInitial(JsonShapeDecorator& shape, PackageSetting& setting) const {
    switch (setting.type) {
    case SettingType::Boolean:
        if (const std::optional<bool> initial = shape.readBoolean()) {
            setting.initial = *initial ? 1 : 0;
        }
        return;
    case SettingType::Integer:
        if (const std::optional<s32> initial = readNumber(shape, setting)) {
            setting.initial = *initial;
            if (*initial < setting.low || *initial > setting.high) {
                refuseBounds(shape, setting, AddonWord::Default);
            }
        }
        return;
    case SettingType::Choice:
        if (const std::optional<JsonText> initial = shape.readString()) {
            const std::optional<usize> place = placeOfChoice(setting, *initial);
            if (place.has_value()) {
                setting.initial = static_cast<s32>(*place);
                return;
            }
            refuseChoices(shape, setting, shape.place(), AddonWord::Default);
        }
        return;
    }
}

std::optional<s32> SettingsBuilder::readNumber(JsonShapeDecorator& shape,
                                               const PackageSetting& setting) const {
    const std::optional<s64> number = shape.readInteger();
    if (!number.has_value()) {
        return std::nullopt;
    }
    if (*number < kLowestNumber || *number > kHighestNumber) {
        refuseBounds(shape, setting, AddonWord::Range);
        return std::nullopt;
    }
    return static_cast<s32>(*number);
}

std::optional<usize> SettingsBuilder::placeOfChoice(const PackageSetting& setting,
                                                    const JsonText& text) const {
    const JsonTextIterator characters(m_text, text);
    for (usize index = 0; index < setting.choiceCount; ++index) {
        if (isSame(characters, JsonTextIterator(m_text, setting.choices.at(index)))) {
            return index;
        }
    }
    return std::nullopt;
}

void SettingsBuilder::refuseField(JsonShapeDecorator& shape, const PackageSetting& setting,
                                  SettingKey key) const {
    shape.refuse(
        PackageRefusal{.code = AddonCode::SettingField,
                       .place = shape.place(),
                       .values = {quotedText(JsonTextIterator(m_text, setting.name)),
                                  RefusalValue::ofText(ManifestKeyFlyweight::spelling(key))}});
}

void SettingsBuilder::refuseBounds(JsonShapeDecorator& shape, const PackageSetting& setting,
                                   AddonWord reason) const {
    shape.refuse(PackageRefusal{.code = AddonCode::SettingBounds,
                                .place = shape.place(),
                                .values = {quotedText(JsonTextIterator(m_text, setting.name)),
                                           RefusalValue::ofWord(reason)}});
}

void SettingsBuilder::refuseChoices(JsonShapeDecorator& shape, const PackageSetting& setting,
                                    usize place, AddonWord reason) const {
    shape.refuse(PackageRefusal{.code = AddonCode::SettingChoices,
                                .place = place,
                                .values = {quotedText(JsonTextIterator(m_text, setting.name)),
                                           RefusalValue::ofWord(reason)}});
}

} // namespace gdl
