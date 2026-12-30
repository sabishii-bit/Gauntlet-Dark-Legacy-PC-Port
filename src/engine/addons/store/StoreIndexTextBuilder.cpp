#include "engine/addons/store/StoreIndexTextBuilder.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include <nlohmann/json.hpp>

#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

using Json = nlohmann::ordered_json;

constexpr int kSpacesForALevel = 2;
constexpr usize kDepthOfTheIndex = 1;
constexpr usize kDepthOfAnEntry = 3;

std::string newLineAt(usize depth) {
    return "\n" + std::string(depth * kSpacesForALevel, ' ');
}

class IndentedObjectBuilder {
public:
    explicit IndentedObjectBuilder(usize depth) : m_depth(depth) {}

    void add(std::string_view key, const Json& value) {
        std::string text;
        for (const char character : value.dump(kSpacesForALevel)) {
            if (character == '\n') {
                text += newLineAt(m_depth);
            } else {
                text += character;
            }
        }
        addAsWritten(key, text);
    }

    void addAsWritten(std::string_view key, std::string_view json) {
        m_members += m_members.empty() ? "" : ",";
        m_members += newLineAt(m_depth);
        m_members += Json(key).dump();
        m_members += ": ";
        m_members += json;
    }

    void addCarried(std::span<const CarriedMember> carried) {
        for (const CarriedMember& member : carried) {
            addAsWritten(member.key, member.json);
        }
    }

    std::string build() const { return "{" + m_members + newLineAt(m_depth - 1) + "}"; }

private:
    usize m_depth;
    std::string m_members;
};

template <class Members> Json objectOf(const Members& members) {
    Json object = Json::object();
    for (const auto& member : members) {
        std::visit([&](const auto& value) { object[member.name] = value; }, member.value);
    }
    return object;
}

template <class Words, class Word> std::string_view wordOf(const Words& words, Word word) {
    return words.at(std::to_underlying(word));
}

std::string textOf(const StoreEntry& entry) {
    using Keys = StoreEntryKeys;
    const StoredLabels& labels = entry.labels;
    IndentedObjectBuilder object(kDepthOfAnEntry);
    object.add(Keys::kId, packageIdText(entry.id));
    object.add(Keys::kAddon, entry.addon.text());
    object.add(Keys::kVersion, labels.version);
    object.add(Keys::kApi, labels.api);
    object.add(Keys::kDraft, labels.draft);
    object.add(Keys::kGameMin, labels.lowestGame);
    object.add(Keys::kIntake, entry.intakeRevision);
    object.add(Keys::kClass, wordOf(kStoredClassWords, labels.packageClass));
    object.add(Keys::kKinds, labels.kinds);
    object.add(Keys::kSize, entry.fileBytes);
    object.add(Keys::kTitle, labels.title);
    object.add(Keys::kAuthor, labels.author);
    object.add(Keys::kSummary, labels.summary);
    object.add(Keys::kLicense, labels.license);
    object.add(Keys::kSave, wordOf(kStoredSaveWords, labels.saveEffect));
    object.add(Keys::kState, wordOf(kStoredStateWords, entry.state));
    object.add(Keys::kEnabled, entry.enabled);
    object.add(Keys::kAdopted, entry.adopted);
    object.add(Keys::kRemoving, entry.removing);
    object.add(Keys::kAdded, entry.addedDay);
    object.add(Keys::kUsed, entry.usedDay);
    object.add(Keys::kSettings, objectOf(entry.settings));
    object.add(Keys::kProblem, entry.problem);
    object.add(Keys::kLastRun, entry.lastRun);
    object.add(Keys::kPreset, objectOf(labels.preset));
    object.addCarried(entry.carried);
    return object.build();
}

std::string textOf(std::span<const StoreEntry> entries) {
    std::string text;
    for (const StoreEntry& entry : entries) {
        text += text.empty() ? "[" : ",";
        text += newLineAt(kDepthOfAnEntry - 1);
        text += textOf(entry);
    }
    return text.empty() ? "[]" : text + newLineAt(kDepthOfTheIndex) + "]";
}

} // namespace

std::optional<std::string> StoreIndexTextBuilder::build(const StoreIndexMemento& index) {
    if (!index.keepsItsLimits()) {
        return std::nullopt;
    }
    IndentedObjectBuilder object(kDepthOfTheIndex);
    object.add(StoreIndexKeys::kSchema, StoreLimits::kIndexSchema);
    object.add(StoreIndexKeys::kMinGame, index.minGame);
    object.addAsWritten(StoreIndexKeys::kPackages, textOf(index.entries));
    object.addCarried(index.carried);
    return object.build() + "\n";
}

} // namespace gdl
