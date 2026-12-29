#include "engine/addons/package/SettingsBuilder.h"

#include <limits>
#include <string_view>

#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr s64 kLowestNumber = std::numeric_limits<s32>::min();
constexpr s64 kHighestNumber = std::numeric_limits<s32>::max();

constexpr std::array kBooleanNeeds{SettingKey::Initial};
constexpr std::array kIntegerNeeds{SettingKey::Low, SettingKey::High, SettingKey::Initial};
constexpr std::array kChoiceNeeds{SettingKey::Choices, SettingKey::Initial};

constexpr std::array kTypes{
    SettingTypeRow{
        .word = "boolean", .type = SettingType::Boolean, .firstLevel = 1, .needs = kBooleanNeeds},
    SettingTypeRow{
        .word = "integer", .type = SettingType::Integer, .firstLevel = 1, .needs = kIntegerNeeds},
    SettingTypeRow{
        .word = "choice", .type = SettingType::Choice, .firstLevel = 1, .needs = kChoiceNeeds},
};

constexpr std::array kScopes{
    SettingScopeRow{.word = "room", .scope = SettingScope::Room, .firstLevel = 1},
    SettingScopeRow{.word = "player", .scope = SettingScope::Player, .firstLevel = 1},
};

usize placeOf(SettingKey key) {
    return static_cast<usize>(key);
}

bool belongsTo(SettingKey key, std::span<const SettingKey> needs) {
    bool belongs = key < SettingKey::Low;
    for (const SettingKey needed : needs) {
        belongs = belongs || needed == key;
    }
    return belongs;
}

} // namespace

SettingsBuilder::SettingsBuilder(const CheckedBytesProxy& text) noexcept : m_text(text) {}

std::span<const SettingTypeRow> SettingsBuilder::types() noexcept {
    return kTypes;
}

std::span<const SettingScopeRow> SettingsBuilder::scopes() noexcept {
    return kScopes;
}

std::string_view SettingsBuilder::wordOf(SettingScope scope) {
    for (const SettingScopeRow& row : kScopes) {
        if (row.scope == scope) {
            return row.word;
        }
    }
    throw CheckedAccessError(AccessFault::Range);
}

std::string_view SettingsBuilder::wordOf(SettingType type) {
    for (const SettingTypeRow& row : kTypes) {
        if (row.type == type) {
            return row.word;
        }
    }
    throw CheckedAccessError(AccessFault::Range);
}

void SettingsBuilder::build(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (!shape.beginList()) {
        return;
    }
    const usize list = shape.depth();
    CountFault count{.list = ManifestKeyFlyweight::spelling(ManifestKey::Settings),
                     .opening = shape.place(),
                     .most = manifest.settings.size()};
    EarlierSettings earlier;
    earlier.opening = count.opening;
    while (shape.nextElement()) {
        ++count.found;
        if (count.found > count.most) {
            refuseCount(shape, count);
            return;
        }
        takeSetting(shape, earlier, manifest);
        shape.passOver(list);
    }
}

void SettingsBuilder::takeSetting(JsonShapeDecorator& shape, EarlierSettings& earlier,
                                  PackageManifest& manifest) const {
    const usize list = shape.depth();
    const usize refusals = shape.refusalCount();
    OpenSetting open;
    shape.beginRecord(ManifestKeyFlyweight::settingRecord());
    const usize record = shape.depth();
    while (const std::optional<usize> member = shape.nextMember()) {
        const SettingKey key = ManifestKeyFlyweight::settingKeyOfRow(*member);
        if (key >= SettingKey::Low && open.needs.empty()) {
            continue;
        }
        if (belongsTo(key, open.needs)) {
            refuseLacking(shape, open, key, record);
            const usize before = shape.refusalCount();
            takeMember(key, shape, earlier, open);
            open.sound.at(placeOf(key)) = shape.refusalCount() == before;
        } else {
            refuseField(shape, open.setting, key);
        }
        open.given.at(placeOf(key)) = true;
        shape.passOver(record);
    }
    refuseLacking(shape, open, SettingKey::Initial, list);
    if (!open.needs.empty() && !open.given.at(placeOf(SettingKey::Initial))) {
        refuseField(shape, open.setting, SettingKey::Initial);
    }
    if (shape.refusalCount() == refusals) {
        manifest.settings.at(manifest.settingCount) = open.setting;
        ++manifest.settingCount;
    }
}

void SettingsBuilder::refuseLacking(JsonShapeDecorator& shape, OpenSetting& open, SettingKey end,
                                    usize depth) const {
    for (const SettingKey needed : open.needs) {
        if (needed < end && !open.given.at(placeOf(needed))) {
            open.given.at(placeOf(needed)) = true;
            refuseField(shape, open.setting, needed);
            shape.passOver(depth);
        }
    }
}

void SettingsBuilder::takeMember(SettingKey key, JsonShapeDecorator& shape,
                                 EarlierSettings& earlier, OpenSetting& open) const {
    switch (key) {
    case SettingKey::Name: takeName(shape, earlier, open.setting); return;
    case SettingKey::Scope: takeScope(shape, earlier, open.setting); return;
    case SettingKey::Type: takeType(shape, open); return;
    case SettingKey::Label:
        open.setting.label = readText(shape, m_text, ManifestKeyFlyweight::spelling(key),
                                      PackageLimits::kLongestLabel);
        return;
    case SettingKey::Low:
        if (const std::optional<s32> low = readNumber(shape, open.setting)) {
            open.setting.low = *low;
        }
        return;
    case SettingKey::High: takeHigh(shape, open); return;
    case SettingKey::Choices: takeChoices(shape, open.setting); return;
    case SettingKey::Initial: takeInitial(shape, open); return;
    }
}

void SettingsBuilder::takeName(JsonShapeDecorator& shape, EarlierSettings& earlier,
                               PackageSetting& setting) const {
    if (const std::optional<JsonText> name = readNewName(
            shape, m_text, ManifestKeyFlyweight::spelling(ManifestKey::Settings), earlier.names)) {
        setting.name = *name;
    }
}

void SettingsBuilder::takeScope(JsonShapeDecorator& shape, EarlierSettings& earlier,
                                PackageSetting& setting) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    for (const SettingScopeRow& row : kScopes) {
        if (!spells(JsonTextIterator(m_text, *word), row.word)) {
            continue;
        }
        setting.scope = row.scope;
        earlier.ofTheRoom += row.scope == SettingScope::Room ? 1 : 0;
        if (row.scope == SettingScope::Room &&
            earlier.ofTheRoom == PackageLimits::kMostRoomSettings + 1) {
            shape.refuse(PackageRefusal{.code = AddonCode::SettingRoomCount,
                                        .place = earlier.opening,
                                        .values = {RefusalValue::ofInteger(earlier.ofTheRoom)}});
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

void SettingsBuilder::takeHigh(JsonShapeDecorator& shape, OpenSetting& open) const {
    const std::optional<s32> high = readNumber(shape, open.setting);
    if (!high.has_value()) {
        return;
    }
    if (open.sound.at(placeOf(SettingKey::Low)) && *high < open.setting.low) {
        refuseBounds(shape, open.setting, AddonWord::Order);
        return;
    }
    open.setting.high = *high;
}

void SettingsBuilder::takeChoices(JsonShapeDecorator& shape, PackageSetting& setting) const {
    if (!shape.beginList()) {
        return;
    }
    const usize list = shape.depth();
    const usize opening = shape.place();
    usize found = 0;
    while (shape.nextElement()) {
        ++found;
        if (found > setting.choices.size()) {
            refuseChoices(shape, setting, opening, AddonWord::Count);
            return;
        }
        takeChoice(shape, setting);
        shape.passOver(list);
    }
    if (found < PackageLimits::kFewestChoices) {
        refuseChoices(shape, setting, opening, AddonWord::Count);
    }
}

void SettingsBuilder::takeChoice(JsonShapeDecorator& shape, PackageSetting& setting) const {
    const std::optional<JsonText> choice =
        readName(shape, m_text, ManifestKeyFlyweight::spelling(SettingKey::Choices));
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

void SettingsBuilder::takeInitial(JsonShapeDecorator& shape, OpenSetting& open) const {
    switch (open.setting.type) {
    case SettingType::Boolean:
        if (const std::optional<bool> initial = shape.readBoolean()) {
            open.setting.initial = *initial ? 1 : 0;
        }
        return;
    case SettingType::Integer: takeInitialNumber(shape, open); return;
    case SettingType::Choice: takeInitialChoice(shape, open); return;
    }
}

void SettingsBuilder::takeInitialNumber(JsonShapeDecorator& shape, OpenSetting& open) const {
    const std::optional<s32> initial = readNumber(shape, open.setting);
    if (!initial.has_value()) {
        return;
    }
    open.setting.initial = *initial;
    const bool boundsAreSound =
        open.sound.at(placeOf(SettingKey::Low)) && open.sound.at(placeOf(SettingKey::High));
    if (boundsAreSound && (*initial < open.setting.low || *initial > open.setting.high)) {
        refuseBounds(shape, open.setting, AddonWord::Default);
    }
}

void SettingsBuilder::takeInitialChoice(JsonShapeDecorator& shape, OpenSetting& open) const {
    const std::optional<JsonText> initial = shape.readString();
    if (!initial.has_value()) {
        return;
    }
    const std::optional<usize> place = placeOfChoice(open.setting, *initial);
    if (place.has_value()) {
        open.setting.initial = static_cast<s32>(*place);
    } else if (open.sound.at(placeOf(SettingKey::Choices))) {
        refuseChoices(shape, open.setting, shape.place(), AddonWord::Default);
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
                       .values = {nameValue(m_text, setting.name),
                                  RefusalValue::ofText(ManifestKeyFlyweight::spelling(key))}});
}

void SettingsBuilder::refuseBounds(JsonShapeDecorator& shape, const PackageSetting& setting,
                                   AddonWord reason) const {
    shape.refuse(
        PackageRefusal{.code = AddonCode::SettingBounds,
                       .place = shape.place(),
                       .values = {nameValue(m_text, setting.name), RefusalValue::ofWord(reason)}});
}

void SettingsBuilder::refuseChoices(JsonShapeDecorator& shape, const PackageSetting& setting,
                                    usize place, AddonWord reason) const {
    shape.refuse(
        PackageRefusal{.code = AddonCode::SettingChoices,
                       .place = place,
                       .values = {nameValue(m_text, setting.name), RefusalValue::ofWord(reason)}});
}

} // namespace gdl
