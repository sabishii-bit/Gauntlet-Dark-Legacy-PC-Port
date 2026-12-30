#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/ReachableIndexIterator.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::ReachableIndexIterator;
using test::ReachedAct;
using test::ReachedActKind;
using test::ReachedStart;

namespace {

using Endings = std::set<std::string>;
using Words = std::vector<std::string>;

constexpr u32 kSeeds = 4;
constexpr usize kActsOfASeed = 150;
constexpr usize kActsOnAFullStore = 20;
constexpr usize kActsToCompare = 40;
constexpr usize kMostTold = 10;
constexpr usize kFieldsOfAPresetToday = 7;
constexpr usize kKindsToday = 2;

const Words kNoFaults;

struct ReachedLists {
    Endings endings;
    Words faults;
    std::set<std::string_view> bounds;
    usize published = 0;
    usize publishedByRefusedActs = 0;
    usize actsWithoutAnEntry = 0;
    usize mostEntries = 0;
};

using BoundOfAnEntry = std::pair<std::string_view, bool>;

bool holdsNumber(const StoreEntry& entry, s32 number) {
    return std::ranges::any_of(entry.settings, [number](const StoredSetting& setting) {
        const s32* const held = std::get_if<s32>(&setting.value);
        return held != nullptr && *held == number;
    });
}

bool holdsLongestWord(const StoreEntry& entry) {
    return std::ranges::any_of(entry.settings, [](const StoredSetting& setting) {
        const std::string* const held = std::get_if<std::string>(&setting.value);
        return held != nullptr && held->size() == PackageLimits::kLongestName &&
               setting.name.size() == PackageLimits::kLongestName;
    });
}

auto boundsOf(const StoreEntry& entry) {
    using Limits = std::numeric_limits<s32>;
    constexpr u16 kHighest = std::numeric_limits<u16>::max();
    const StoredLabels& labels = entry.labels;
    return std::to_array<BoundOfAnEntry>({
        {"shortest add-on id", entry.addon.text().size() == PackageLimits::kShortestAddonId},
        {"longest add-on id", entry.addon.text().size() == PackageLimits::kLongestAddonId},
        {"lowest version", labels.version == VersionNumbers{}},
        {"highest version", labels.version == VersionNumbers{kHighest, kHighest, kHighest}},
        {"highest game", labels.lowestGame == test::recovered::kGame},
        {"shortest title", labels.title.size() == 1},
        {"longest title", labels.title == std::string(PackageLimits::kLongestTitle, '"')},
        {"longest author", labels.author == std::string(PackageLimits::kLongestAuthor, '\\')},
        {"longest summary", labels.summary.size() == PackageLimits::kLongestSummary},
        {"longest license", labels.license.size() == PackageLimits::kLongestLicense},
        {"most kinds", labels.kinds.size() == kKindsToday},
        {"whole preset", labels.preset.size() == kFieldsOfAPresetToday},
        {"no settings", entry.settings.empty()},
        {"most settings", entry.settings.size() == PackageLimits::kMostSettings},
        {"lowest number", holdsNumber(entry, Limits::min())},
        {"highest number", holdsNumber(entry, Limits::max())},
        {"longest word", holdsLongestWord(entry)},
        {"first day", entry.addedDay == 0},
        {"latest day", entry.addedDay == StoreLimits::kLatestDay},
        {"installed and on", entry.state == StoredState::Installed && entry.enabled},
        {"received and on", entry.state == StoredState::Received && entry.enabled},
        {"adopted", entry.adopted},
        {"being removed", entry.removing},
    });
}

std::string faultOf(const IndexReading& reading, std::string_view text) {
    if (reading.verdict != IndexVerdict::Sound) {
        return std::format("damage {}", kIndexDamageWords.at(std::to_underlying(reading.damage)));
    }
    if (reading.dropped != 0) {
        return std::format("{} entries dropped", reading.dropped);
    }
    return StoreIndexTextBuilder::build(reading.index) == text ? "" : "other bytes when written";
}

void takeText(ReachedLists& reached, std::string_view text, std::string_view place) {
    const IndexReading reading = test::recovered::readingOf(text);
    const std::string fault = faultOf(reading, text);
    if (!fault.empty() && reached.faults.size() < kMostTold) {
        reached.faults.push_back(std::format("{}: {}", place, fault));
    }
    ++reached.published;
    reached.mostEntries = std::max(reached.mostEntries, reading.index.entries.size());
    for (const StoreEntry& entry : reading.index.entries) {
        for (const auto& [bound, isReached] : boundsOf(entry)) {
            if (isReached) {
                reached.bounds.insert(bound);
            }
        }
    }
}

bool namesNoEntry(std::string_view code) {
    return code == "store.unknown-package" || code == "store.ambiguous-id";
}

std::string endingOf(ReachedActKind kind, std::string_view code) {
    return std::format("{}: {}", test::kReachedActWords.at(std::to_underlying(kind)),
                       code.empty() ? "done" : code);
}

void run(ReachedLists& reached, u32 seed, ReachedStart start, usize acts) {
    ReachableIndexIterator iterator(seed, start);
    for (usize number = 1; number <= acts; ++number) {
        const ReachedAct act = iterator.next();
        if (namesNoEntry(act.code)) {
            ++reached.actsWithoutAnEntry;
        } else {
            reached.endings.insert(endingOf(act.kind, act.code));
        }
        reached.publishedByRefusedActs += act.code.empty() ? 0 : act.published.size();
        for (const std::string& text : act.published) {
            takeText(reached, text, std::format("seed {}, act {}", seed, number));
        }
    }
}

std::set<std::string_view> everyBound() {
    const StoreEntry anyEntry(PackageId{}, StoredAddonId::fromText("lamp").value());
    std::set<std::string_view> every;
    for (const auto& [bound, isReached] : boundsOf(anyEntry)) {
        every.insert(bound);
    }
    return every;
}

std::vector<ReachedAct> actsOf(u32 seed) {
    ReachableIndexIterator iterator(seed);
    std::vector<ReachedAct> acts;
    std::generate_n(std::back_inserter(acts), kActsToCompare,
                    [&iterator] { return iterator.next(); });
    return acts;
}

} // namespace

TEST_CASE("every list that the acts on a store write is read back whole and written the same again",
          "[addons][store]") {
    ReachedLists reached;
    for (u32 seed = 1; seed <= kSeeds; ++seed) {
        run(reached, seed, ReachedStart::NoStore, kActsOfASeed);
    }
    CHECK(reached.faults == kNoFaults);
    CHECK(reached.published > kActsOfASeed);
    CHECK(reached.bounds == everyBound());

    CHECK(reached.endings == Endings{"install: done", "put in by hand: done", "open again: done",
                                     "switch on: done", "switch on: definition.clash",
                                     "switch off: done", "move: done", "set at a bound: done",
                                     "set each at a bound: done", "set past a bound: setting.value",
                                     "remove: done"});
    CHECK(reached.actsWithoutAnEntry > 0);
    CHECK(reached.publishedByRefusedActs == 0);
}

TEST_CASE("a list of the most entries is read back whole, and no further package enters it",
          "[addons][store]") {
    ReachedLists reached;
    run(reached, 1, ReachedStart::OneEntryBelowTheMost, kActsOnAFullStore);
    CHECK(reached.faults == kNoFaults);
    CHECK(reached.mostEntries == StoreLimits::kMostEntries);
    CHECK(reached.endings.contains("install: done"));
    CHECK(reached.endings.contains("install: store.full"));
}

TEST_CASE("a seed always gives the same acts and lists, and another seed gives others",
          "[addons][store]") {
    const std::vector<ReachedAct> first = actsOf(1);
    CHECK(actsOf(1) == first);
    CHECK(actsOf(2) != first);
}
