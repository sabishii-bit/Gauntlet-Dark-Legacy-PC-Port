#include "engine/addons/package/PackageManifest.h"

#include <utility>

#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

namespace {

bool holdOptional(const ManifestBytes& bytes, const std::optional<JsonText>& text) {
    return !text.has_value() || bytes.hold(*text);
}

bool holdHead(const PackageManifest& manifest) {
    const ManifestBytes& bytes = manifest.bytes;
    bool held = bytes.hold(manifest.id) && bytes.hold(manifest.title) &&
                holdOptional(bytes, manifest.author) && holdOptional(bytes, manifest.summary) &&
                holdOptional(bytes, manifest.license);
    for (usize index = 0; index < manifest.moduleCount; ++index) {
        held = held && bytes.hold(manifest.modules.at(index));
    }
    return held;
}

bool holdEntry(const ManifestBytes& bytes, const ProvidedEntry& entry) {
    bool held = bytes.hold(entry.name);
    for (const EntryValue& value : entry.values) {
        held = held && bytes.hold(value.text);
    }
    return held;
}

bool levelPartsKeepTheirLimits(const PackageManifest& manifest) {
    bool kept = true;
    for (usize index = 0; index < manifest.levelPartCount; ++index) {
        const LevelPart& named = manifest.levelParts.at(index);
        kept = kept && manifest.bytes.hold(named.level.source) &&
               manifest.bytes.hold(named.level.level) && named.entry < manifest.providedCount &&
               named.field < kMostEntryValues && named.part < PackageLimits::kMostParts;
    }
    return kept;
}

bool holdPaletteEntry(const ManifestBytes& bytes, const PaletteEntry& entry) {
    return bytes.hold(entry.name) && bytes.hold(entry.reference.source) &&
           bytes.hold(entry.reference.scope) && bytes.hold(entry.reference.object) &&
           (!entry.lender.has_value() ||
            (bytes.hold((*entry.lender).source) && bytes.hold((*entry.lender).level)));
}

bool holdSetting(const ManifestBytes& bytes, const PackageSetting& setting) {
    bool held = bytes.hold(setting.name) && holdOptional(bytes, setting.label);
    for (const JsonText& choice : setting.choices) {
        held = held && bytes.hold(choice);
    }
    return held;
}

bool startsInsideItsBounds(const PackageSetting& setting) {
    switch (setting.type) {
    case SettingType::Boolean:
        return setting.choiceCount == 0 && (setting.initial == 0 || setting.initial == 1);
    case SettingType::Integer:
        return setting.choiceCount == 0 && setting.low <= setting.initial &&
               setting.initial <= setting.high;
    case SettingType::Choice:
        return setting.choiceCount >= PackageLimits::kFewestChoices &&
               setting.choiceCount <= setting.choices.size() && setting.initial >= 0 &&
               std::cmp_less(setting.initial, setting.choiceCount);
    }
    return false;
}

bool countsKeepTheirLimits(const PackageManifest& manifest) {
    return manifest.moduleCount <= manifest.modules.size() && manifest.providedCount > 0 &&
           manifest.providedCount <= manifest.provided.size() &&
           manifest.levelPartCount <= manifest.levelParts.size() &&
           manifest.paletteCount <= manifest.palette.size() &&
           manifest.settingCount <= manifest.settings.size();
}

bool settingsKeepTheirLimits(const PackageManifest& manifest) {
    bool kept = true;
    usize ofTheRoom = 0;
    for (usize index = 0; index < manifest.settingCount; ++index) {
        const PackageSetting& setting = manifest.settings.at(index);
        kept = kept && holdSetting(manifest.bytes, setting) && startsInsideItsBounds(setting);
        ofTheRoom += setting.scope == SettingScope::Room ? 1 : 0;
    }
    return kept && ofTheRoom <= PackageLimits::kMostRoomSettings;
}

} // namespace

ManifestBytes::ManifestBytes(std::vector<u8> bytes) noexcept : m_bytes(std::move(bytes)) {}

bool ManifestBytes::hold(const JsonText& text) const noexcept {
    return text.place <= m_bytes.size() && text.length <= m_bytes.size() - text.place;
}

std::string ManifestBytes::characters(const JsonText& text) const {
    std::string out;
    appendCharacters(out, JsonTextIterator(CheckedBytesProxy(m_bytes), text));
    return out;
}

bool PackageManifest::keepsItsLimits() const {
    if (!countsKeepTheirLimits(*this) || !holdHead(*this) || !levelPartsKeepTheirLimits(*this) ||
        !settingsKeepTheirLimits(*this)) {
        return false;
    }
    bool held = true;
    for (usize index = 0; index < providedCount; ++index) {
        held = held && holdEntry(bytes, provided.at(index));
    }
    for (usize index = 0; index < paletteCount; ++index) {
        held = held && holdPaletteEntry(bytes, palette.at(index));
    }
    return held;
}

} // namespace gdl
