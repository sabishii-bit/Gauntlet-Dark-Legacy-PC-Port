#include "engine/addons/packing/ManifestTextBuilder.h"

#include <algorithm>
#include <format>
#include <optional>
#include <stdexcept>
#include <vector>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/addons/packing/CanonicalJsonBuilder.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

struct FieldSite {
    usize entry = 0;
    usize field = 0;
};

class ManifestWriting {
public:
    ManifestWriting(const PackageManifest& manifest, const PackageKindCatalog& kinds,
                    std::span<const std::string_view> partNames)
        : m_manifest(manifest), m_kinds(kinds), m_partNames(partNames) {}

    std::string written(std::span<const std::string_view> expansions) {
        m_json.beginObject();
        addHead();
        addTexts();
        addLowestGame();
        addExpansions(expansions);
        addModules();
        addProvided();
        addPalette();
        addSettings();
        m_json.endObject();
        return m_json.text();
    }

private:
    std::string characters(const JsonText& text) const { return m_manifest.bytes.characters(text); }

    template <typename Key> void addText(Key key, const JsonText& text) {
        m_json.addKey(ManifestKeyFlyweight::spelling(key));
        m_json.addString(characters(text));
    }

    template <typename Key> void addTextIfGiven(Key key, const std::optional<JsonText>& text) {
        if (text) {
            addText(key, *text);
        }
    }

    template <typename Key> void addNumber(Key key, s64 number) {
        m_json.addKey(ManifestKeyFlyweight::spelling(key));
        m_json.addInteger(number);
    }

    void addVersion(std::string_view key, const VersionNumbers& version) {
        m_json.addKey(key);
        m_json.beginArray();
        for (const u16 number : version) {
            m_json.addInteger(number);
        }
        m_json.endArray();
    }

    void addSorted(ManifestKey key, std::vector<std::string> words) {
        std::ranges::sort(words);
        m_json.addKey(ManifestKeyFlyweight::spelling(key));
        m_json.beginArray();
        for (const std::string& word : words) {
            m_json.addString(word);
        }
        m_json.endArray();
    }

    void addHead() {
        addNumber(ManifestKey::Format, m_manifest.format);
        addText(ManifestKey::Id, m_manifest.id);
        addVersion(ManifestKeyFlyweight::spelling(ManifestKey::Version), m_manifest.version);
        addNumber(ManifestKey::Api, m_manifest.api);
        if (m_manifest.draft) {
            addNumber(ManifestKey::Draft, *m_manifest.draft);
        }
    }

    void addTexts() {
        addText(ManifestKey::Title, m_manifest.title);
        addTextIfGiven(ManifestKey::Author, m_manifest.author);
        addTextIfGiven(ManifestKey::Summary, m_manifest.summary);
        addTextIfGiven(ManifestKey::License, m_manifest.license);
    }

    void addLowestGame() {
        if (m_manifest.lowestGame) {
            m_json.addKey(ManifestKeyFlyweight::spelling(ManifestKey::Game));
            m_json.beginObject();
            addVersion(kLowestGameKey, *m_manifest.lowestGame);
            m_json.endObject();
        }
    }

    void addExpansions(std::span<const std::string_view> expansions) {
        std::vector<std::string> declared;
        for (usize index = 0; index < expansions.size(); ++index) {
            if (m_manifest.expansions.at(index)) {
                declared.emplace_back(expansions[index]);
            }
        }
        if (!declared.empty()) {
            addSorted(ManifestKey::Expansions, std::move(declared));
        }
    }

    void addModules() {
        std::vector<std::string> modules;
        for (usize index = 0; index < m_manifest.moduleCount; ++index) {
            modules.push_back(characters(m_manifest.modules.at(index)));
        }
        addSorted(ManifestKey::Uses, std::move(modules));
    }

    void addProvided() {
        m_json.addKey(ManifestKeyFlyweight::spelling(ManifestKey::Provides));
        m_json.beginArray();
        for (usize index = 0; index < m_manifest.providedCount; ++index) {
            addEntry(index);
        }
        m_json.endArray();
    }

    void addEntry(usize index) {
        const ProvidedEntry& entry = m_manifest.provided.at(index);
        const PackageKind& kind =
            m_kinds.kind(m_kinds.indexOfNumber(entry.kind).value_or(m_kinds.all().size()));
        m_json.beginObject();
        m_json.addKey(ManifestKeyFlyweight::spelling(EntryKey::Kind));
        m_json.addString(kind.name);
        addText(EntryKey::Name, entry.name);
        for (usize field = 0; field < kind.fields.size(); ++field) {
            const EntryValue& value = entry.values.at(field);
            if (value.given) {
                m_json.addKey(kind.fields[field].key);
                addValue(kind.fields[field], value, FieldSite{.entry = index, .field = field});
            }
        }
        m_json.endObject();
    }

    void addValue(const KindField& field, const EntryValue& value, const FieldSite& site) {
        switch (field.form) {
        case KindFieldForm::Part: addPartName(static_cast<usize>(value.number)); return;
        case KindFieldForm::Word: m_json.addString(characters(value.text)); return;
        case KindFieldForm::Boolean: m_json.addBoolean(value.number != 0); return;
        case KindFieldForm::LevelMap: addLevelParts(site); return;
        default: throw std::logic_error("an entry of a manifest holds no value of this form");
        }
    }

    void addPartName(usize part) {
        if (part >= m_partNames.size()) {
            throw std::out_of_range("a manifest names a part that is not in the list");
        }
        m_json.addString(m_partNames[part]);
    }

    void addLevelParts(const FieldSite& site) {
        m_json.beginObject();
        for (usize index = 0; index < m_manifest.levelPartCount; ++index) {
            const LevelPart& named = m_manifest.levelParts.at(index);
            if (named.entry == site.entry && named.field == site.field) {
                m_json.addKey(levelOf(named.level));
                addPartName(named.part);
            }
        }
        m_json.endObject();
    }

    std::string levelOf(const LevelKey& level) const {
        return std::format("{}:{}", characters(level.source), characters(level.level));
    }

    void addPalette() {
        if (m_manifest.paletteCount == 0) {
            return;
        }
        m_json.addKey(ManifestKeyFlyweight::spelling(ManifestKey::Palette));
        m_json.beginArray();
        for (usize index = 0; index < m_manifest.paletteCount; ++index) {
            addPaletteEntry(m_manifest.palette.at(index));
        }
        m_json.endArray();
    }

    void addPaletteEntry(const PaletteEntry& entry) {
        const std::span<const PaletteKindRow> kinds = m_kinds.paletteKinds();
        if (entry.kind >= kinds.size()) {
            throw std::out_of_range("a palette names a kind that is not in the table");
        }
        m_json.beginObject();
        addText(PaletteKey::Name, entry.name);
        m_json.addKey(ManifestKeyFlyweight::spelling(PaletteKey::Kind));
        m_json.addString(kinds[entry.kind].name);
        m_json.addKey(ManifestKeyFlyweight::spelling(PaletteKey::Reference));
        m_json.addString(std::format("{}:{}#{}", characters(entry.reference.source),
                                     characters(entry.reference.scope),
                                     characters(entry.reference.object)));
        if (entry.lender) {
            m_json.addKey(ManifestKeyFlyweight::spelling(PaletteKey::Lender));
            m_json.addString(levelOf(*entry.lender));
        }
        m_json.endObject();
    }

    void addSettings() {
        if (m_manifest.settingCount == 0) {
            return;
        }
        m_json.addKey(ManifestKeyFlyweight::spelling(ManifestKey::Settings));
        m_json.beginArray();
        for (usize index = 0; index < m_manifest.settingCount; ++index) {
            addSetting(m_manifest.settings.at(index));
        }
        m_json.endArray();
    }

    void addSetting(const PackageSetting& setting) {
        m_json.beginObject();
        addText(SettingKey::Name, setting.name);
        m_json.addKey(ManifestKeyFlyweight::spelling(SettingKey::Scope));
        m_json.addString(SettingsBuilder::wordOf(setting.scope));
        m_json.addKey(ManifestKeyFlyweight::spelling(SettingKey::Type));
        m_json.addString(SettingsBuilder::wordOf(setting.type));
        addTextIfGiven(SettingKey::Label, setting.label);
        switch (setting.type) {
        case SettingType::Boolean:
            m_json.addKey(ManifestKeyFlyweight::spelling(SettingKey::Initial));
            m_json.addBoolean(setting.initial != 0);
            break;
        case SettingType::Integer:
            addNumber(SettingKey::Low, setting.low);
            addNumber(SettingKey::High, setting.high);
            addNumber(SettingKey::Initial, setting.initial);
            break;
        case SettingType::Choice: addChoices(setting); break;
        }
        m_json.endObject();
    }

    void addChoices(const PackageSetting& setting) {
        m_json.addKey(ManifestKeyFlyweight::spelling(SettingKey::Choices));
        m_json.beginArray();
        for (usize index = 0; index < setting.choiceCount; ++index) {
            m_json.addString(characters(setting.choices.at(index)));
        }
        m_json.endArray();
        addText(SettingKey::Initial, setting.choices.at(static_cast<usize>(setting.initial)));
    }

    const PackageManifest& m_manifest;
    const PackageKindCatalog& m_kinds;
    std::span<const std::string_view> m_partNames;
    CanonicalJsonBuilder m_json;
};

} // namespace

ManifestTextBuilder::ManifestTextBuilder(const PackageKindCatalog& kinds,
                                         std::span<const std::string_view> expansions) noexcept
    : m_kinds(kinds), m_expansions(expansions) {}

std::string ManifestTextBuilder::build(const PackageManifest& manifest,
                                       std::span<const std::string_view> partNames) const {
    return ManifestWriting(manifest, m_kinds, partNames).written(m_expansions);
}

} // namespace gdl
