#include "engine/addons/store/StoreIndexReadBuilder.h"

#include <algorithm>
#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

using Json = nlohmann::ordered_json;

template <class Number>
concept WholeNumber = std::integral<Number> && !std::same_as<Number, bool>;

class MemberValueAdapter {
public:
    static bool take(const Json& value, bool& target) {
        if (!value.is_boolean()) {
            return false;
        }
        target = value.get<bool>();
        return true;
    }

    template <WholeNumber Number> static bool take(const Json& value, Number& target) {
        if (value.is_number_unsigned()) {
            return takeInRange(value.get<u64>(), target);
        }
        return value.is_number_integer() && takeInRange(value.get<s64>(), target);
    }

    static bool take(const Json& value, std::string& target) {
        if (!value.is_string()) {
            return false;
        }
        target = value.get<std::string>();
        return true;
    }

    static bool take(const Json& value, VersionNumbers& target) {
        if (!value.is_array() || value.size() != target.size()) {
            return false;
        }
        usize place = 0;
        return std::ranges::all_of(target,
                                   [&](u16& number) { return take(value.at(place++), number); });
    }

    static bool take(const Json& value, PackageClass& target) {
        return takeWord(value, kStoredClassWords, target);
    }

    static bool take(const Json& value, SaveEffect& target) {
        return takeWord(value, kStoredSaveWords, target);
    }

    static bool take(const Json& value, StoredState& target) {
        return takeWord(value, kStoredStateWords, target);
    }

    static bool take(const Json& value, std::vector<std::string>& target) {
        return value.is_array() && std::ranges::all_of(value, [&](const Json& name) {
                   return take(name, target.emplace_back());
               });
    }

    template <class... Kinds> static bool take(const Json& value, std::variant<Kinds...>& target) {
        return (take(value, target.template emplace<Kinds>()) || ...);
    }

    template <class Member> static bool take(const Json& value, std::vector<Member>& target) {
        if (!value.is_object()) {
            return false;
        }
        for (const auto& [name, written] : value.items()) {
            Member& member = target.emplace_back();
            member.name = name;
            if (!take(written, member.value)) {
                return false;
            }
        }
        return true;
    }

private:
    template <class Written, class Number>
    static bool takeInRange(Written written, Number& target) {
        if (!std::in_range<Number>(written)) {
            return false;
        }
        target = static_cast<Number>(written);
        return true;
    }

    template <class Words, class Word>
    static bool takeWord(const Json& value, const Words& words, Word& target) {
        std::string text;
        if (!take(value, text)) {
            return false;
        }
        for (usize number = 0; number < words.size(); ++number) {
            if (words.at(number) == text) {
                target = static_cast<Word>(number);
                return true;
            }
        }
        return false;
    }
};

template <class Value> bool takeMember(const Json& object, std::string_view key, Value& target) {
    const auto member = object.find(key);
    return member != object.end() && MemberValueAdapter::take(*member, target);
}

std::vector<CarriedMember> carriedBy(const Json& object, std::span<const std::string_view> known) {
    std::vector<CarriedMember> carried;
    for (const auto& [key, value] : object.items()) {
        if (std::ranges::find(known, std::string_view(key)) == known.end()) {
            carried.push_back({.key = key, .json = value.dump()});
        }
    }
    return carried;
}

bool takeDay(const Json& element, std::string_view key, u32 today, u32& day) {
    if (!takeMember(element, key, day) || day > StoreLimits::kLatestDay) {
        return false;
    }
    day = std::min(day, today);
    return true;
}

bool takeLabels(const Json& element, StoredLabels& labels) {
    using Keys = StoreEntryKeys;
    return takeMember(element, Keys::kVersion, labels.version) &&
           takeMember(element, Keys::kApi, labels.api) &&
           takeMember(element, Keys::kDraft, labels.draft) &&
           takeMember(element, Keys::kGameMin, labels.lowestGame) &&
           takeMember(element, Keys::kClass, labels.packageClass) &&
           takeMember(element, Keys::kKinds, labels.kinds) &&
           takeMember(element, Keys::kTitle, labels.title) &&
           takeMember(element, Keys::kAuthor, labels.author) &&
           takeMember(element, Keys::kSummary, labels.summary) &&
           takeMember(element, Keys::kLicense, labels.license) &&
           takeMember(element, Keys::kSave, labels.saveEffect) &&
           takeMember(element, Keys::kPreset, labels.preset);
}

bool takeFacts(const Json& element, u32 today, StoreEntry& entry) {
    using Keys = StoreEntryKeys;
    return takeLabels(element, entry.labels) &&
           takeMember(element, Keys::kIntake, entry.intakeRevision) &&
           takeMember(element, Keys::kSize, entry.fileBytes) &&
           takeMember(element, Keys::kState, entry.state) &&
           takeMember(element, Keys::kEnabled, entry.enabled) &&
           takeMember(element, Keys::kAdopted, entry.adopted) &&
           takeMember(element, Keys::kRemoving, entry.removing) &&
           takeDay(element, Keys::kAdded, today, entry.addedDay) &&
           takeDay(element, Keys::kUsed, today, entry.usedDay) &&
           takeMember(element, Keys::kSettings, entry.settings) &&
           takeMember(element, Keys::kProblem, entry.problem) &&
           takeMember(element, Keys::kLastRun, entry.lastRun);
}

std::optional<StoreEntryIdentity> identityOf(const Json& element) {
    std::string idText;
    std::string addonText;
    if (!takeMember(element, StoreEntryKeys::kId, idText) ||
        !takeMember(element, StoreEntryKeys::kAddon, addonText)) {
        return std::nullopt;
    }
    const std::optional<PackageId> id = PackageIdTextAdapter::fromText(idText);
    const std::optional<StoredAddonId> addon = StoredAddonId::fromText(addonText);
    if (!id || !addon) {
        return std::nullopt;
    }
    return StoreEntryIdentity{.id = *id, .addon = *addon};
}

std::optional<StoreEntry> entryOf(const Json& element, const StoreEntryIdentity& identity,
                                  u32 today) {
    StoreEntry entry(identity.id, identity.addon);
    if (!takeFacts(element, today, entry)) {
        return std::nullopt;
    }
    entry.carried = carriedBy(element, StoreEntryKeys::kInOrder);
    return entry.keepsItsLimits() ? std::optional(std::move(entry)) : std::nullopt;
}

bool isListed(std::span<const StoreEntry> entries, const PackageId& id) {
    return std::ranges::contains(entries, id, &StoreEntry::id);
}

bool isOn(std::span<const StoreEntry> entries, const StoredAddonId& addon) {
    return std::ranges::any_of(
        entries, [&](const StoreEntry& entry) { return entry.enabled && entry.addon == addon; });
}

void readEntries(const Json& packages, std::span<const usize> brokenElements, u32 today,
                 IndexReading& reading) {
    std::vector<StoreEntry>& entries = reading.index.entries;
    for (usize number = 0; number < packages.size(); ++number) {
        const Json& element = packages.at(number);
        const std::optional<StoreEntryIdentity> identity = identityOf(element);
        std::optional<StoreEntry> entry;
        if (identity && !std::ranges::binary_search(brokenElements, number)) {
            entry = entryOf(element, *identity, today);
        }
        if (!entry || isListed(entries, entry->id)) {
            ++reading.dropped;
            if (identity) {
                reading.droppedIdentities.push_back(*identity);
            }
            continue;
        }
        entry->enabled = entry->enabled && !isOn(entries, entry->addon);
        entries.push_back(*std::move(entry));
    }
    std::erase_if(reading.droppedIdentities, [&](const StoreEntryIdentity& identity) {
        return isListed(entries, identity.id);
    });
}

IndexReading damagedBy(IndexDamage damage) {
    IndexReading reading;
    reading.verdict = IndexVerdict::Damaged;
    reading.damage = damage;
    return reading;
}

IndexReading newerThan(std::optional<VersionNumbers> neededGame) {
    IndexReading reading;
    reading.verdict = IndexVerdict::Newer;
    reading.neededGame = neededGame;
    return reading;
}

IndexReading readingOf(const Json& root, const IndexShape& shape, const VersionNumbers& game,
                       u32 today) {
    if (!root.is_object()) {
        return damagedBy(IndexDamage::NoObject);
    }
    u64 schema = 0;
    IndexReading reading;
    const bool hasSchema = takeMember(root, StoreIndexKeys::kSchema, schema) && schema > 0;
    const bool hasMinGame = takeMember(root, StoreIndexKeys::kMinGame, reading.index.minGame);
    if (schema > StoreLimits::kIndexSchema) {
        return newerThan(std::nullopt);
    }
    if (hasMinGame && reading.index.minGame > game) {
        return newerThan(reading.index.minGame);
    }
    if (!hasSchema) {
        return damagedBy(IndexDamage::Schema);
    }
    if (!hasMinGame) {
        return damagedBy(IndexDamage::MinGame);
    }
    if (shape.repeatsAKey) {
        return damagedBy(IndexDamage::RepeatedKey);
    }
    const auto packages = root.find(StoreIndexKeys::kPackages);
    if (packages == root.end() || !packages->is_array() ||
        packages->size() > StoreLimits::kMostEntries) {
        return damagedBy(IndexDamage::Packages);
    }
    readEntries(*packages, shape.brokenElements, today, reading);
    reading.index.carried = carriedBy(root, StoreIndexKeys::kInOrder);
    reading.verdict = IndexVerdict::Sound;
    return reading;
}

} // namespace

IndexReading StoreIndexReadBuilder::build(std::string_view text, const VersionNumbers& game,
                                          u32 today) {
    if (text.empty() || text.size() > StoreLimits::kMostIndexBytes) {
        return damagedBy(IndexDamage::Length);
    }
    return readWithinMemory([&] {
        const IndexShape shape = IndexShapeVisitor::visit(text);
        return shape.damage == IndexDamage::None ? readingOf(Json::parse(text), shape, game, today)
                                                 : damagedBy(shape.damage);
    });
}

} // namespace gdl
