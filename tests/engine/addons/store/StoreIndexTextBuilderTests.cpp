#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view kEmptyIndex = R"({
  "schema": 1,
  "minGame": [
    1,
    1,
    3
  ],
  "packages": []
}
)";

constexpr std::string_view kIndexWithOneEntry = R"({
  "schema": 1,
  "minGame": [
    1,
    1,
    3
  ],
  "packages": [
    {
      "id": "0ab19f55555555555555555555555555555555555555555555555555555555f7",
      "addon": "last-stand",
      "version": [
        0,
        3,
        65535
      ],
      "api": 5,
      "draft": 2,
      "gameMin": [
        1,
        2,
        0
      ],
      "intake": 1,
      "class": "shared",
      "kinds": [
        "room-preset",
        "stage-list"
      ],
      "size": 1482240,
      "title": "The \"Last\" Stand",
      "author": "A\\B",
      "summary": "Hold the hall.",
      "license": "CC0-1.0",
      "save": "play",
      "state": "installed",
      "enabled": true,
      "adopted": false,
      "removing": false,
      "added": 20515,
      "used": 20530,
      "settings": {
        "pace": -25,
        "banner": true,
        "mood": "dark"
      },
      "problem": "package.corrupt",
      "lastRun": "package.changed",
      "preset": {
        "difficulty": "hard",
        "auto-aim": false
      }
    }
  ]
}
)";

constexpr std::string_view kIndexWithATombstone = R"({
  "schema": 1,
  "minGame": [
    1,
    1,
    3
  ],
  "packages": [
    {
      "id": "0ab19f55555555555555555555555555555555555555555555555555555555f7",
      "addon": "last-stand",
      "version": [
        0,
        0,
        0
      ],
      "api": 1,
      "draft": 0,
      "gameMin": [
        0,
        0,
        0
      ],
      "intake": 1,
      "class": "local",
      "kinds": [],
      "size": 31,
      "title": "Last Stand",
      "author": "",
      "summary": "",
      "license": "",
      "save": "none",
      "state": "received",
      "enabled": false,
      "adopted": true,
      "removing": true,
      "added": 0,
      "used": 0,
      "settings": {},
      "problem": "",
      "lastRun": "",
      "preset": {}
    }
  ]
}
)";

StoreEntry smallestEntry() {
    PackageId id;
    id.bytes.fill(0x55);
    std::ranges::copy(std::array<u8, 3>{0x0A, 0xB1, 0x9F}, id.bytes.begin());
    id.bytes.back() = 0xF7;
    StoreEntry entry(id, StoredAddonId::fromText("last-stand").value());
    entry.labels.api = 1;
    entry.labels.title = "Last Stand";
    entry.intakeRevision = 1;
    entry.fileBytes = 31;
    return entry;
}

StoreEntry entryWithEveryFact() {
    StoreEntry entry = smallestEntry();
    entry.labels = {
        .version = {0, 3, 65'535},
        .api = 5,
        .draft = 2,
        .lowestGame = {1, 2, 0},
        .packageClass = PackageClass::Shared,
        .kinds = {"room-preset", "stage-list"},
        .title = "The \"Last\" Stand",
        .author = "A\\B",
        .summary = "Hold the hall.",
        .license = "CC0-1.0",
        .saveEffect = SaveEffect::Play,
        .preset = {{.name = "difficulty", .value = "hard"}, {.name = "auto-aim", .value = false}}};
    entry.fileBytes = 1'482'240;
    entry.state = StoredState::Installed;
    entry.enabled = true;
    entry.addedDay = 20'515;
    entry.usedDay = 20'530;
    entry.settings = {{.name = "pace", .value = -25},
                      {.name = "banner", .value = true},
                      {.name = "mood", .value = "dark"}};
    entry.problem = "package.corrupt";
    entry.lastRun = "package.changed";
    return entry;
}

std::string longestName(usize number) {
    std::string name = "n" + std::to_string(100 + number);
    name.resize(StoreLimits::kLongestEntryName, 'x');
    return name;
}

std::vector<std::string> longestNames(usize count) {
    std::vector<std::string> names;
    for (usize number = 0; number < count; ++number) {
        names.push_back(longestName(number));
    }
    return names;
}

StoreEntry fullestEntry(u8 number) {
    constexpr u16 kMost = std::numeric_limits<u16>::max();
    PackageId id;
    id.bytes.fill(number);
    StoreEntry entry(id, StoredAddonId::fromText(longestName(number)).value());
    entry.labels = {.version = {kMost, kMost, kMost},
                    .api = kMost,
                    .draft = kMost,
                    .lowestGame = {kMost, kMost, kMost},
                    .packageClass = PackageClass::Shared,
                    .kinds = longestNames(StoreLimits::kMostEntryKinds),
                    .title = std::string(48, '"'),
                    .author = std::string(48, '"'),
                    .summary = std::string(160, '"'),
                    .license = std::string(32, '"'),
                    .saveEffect = SaveEffect::More,
                    .preset = {}};
    for (const std::string& name : longestNames(StoreLimits::kMostPresetFields)) {
        entry.labels.preset.push_back({.name = name, .value = name});
    }
    for (const std::string& name : longestNames(StoreLimits::kMostEntrySettings)) {
        entry.settings.push_back({.name = name, .value = name});
    }
    entry.intakeRevision = kMost;
    entry.fileBytes = StoreLimits::kMostPackageBytes;
    entry.state = StoredState::Installed;
    entry.addedDay = StoreLimits::kLatestDay;
    entry.usedDay = StoreLimits::kLatestDay;
    entry.problem = std::string(StoreLimits::kLongestStoredCode, 'p');
    entry.lastRun = std::string(StoreLimits::kLongestStoredCode, 'r');
    return entry;
}

StoreIndexMemento indexOf(std::vector<StoreEntry> entries) {
    StoreIndexMemento index;
    index.entries = std::move(entries);
    return index;
}

std::string textOf(const StoreIndexMemento& index) {
    const std::optional<std::string> text = StoreIndexTextBuilder::build(index);
    REQUIRE(text.has_value());
    return text.value();
}

std::vector<std::string> keysOf(const Json& object) {
    std::vector<std::string> keys;
    for (const auto& member : object.items()) {
        keys.push_back(member.key());
    }
    return keys;
}

} // namespace

TEST_CASE("the text of an empty list of add-ons is always the same", "[addons][store]") {
    CHECK(textOf({}) == kEmptyIndex);
}

TEST_CASE("the text of an entry holds every fact in its order", "[addons][store]") {
    CHECK(textOf(indexOf({entryWithEveryFact()})) == kIndexWithOneEntry);
}

TEST_CASE("the text of a tombstone has every key, the empty ones too", "[addons][store]") {
    StoreEntry entry = smallestEntry();
    entry.adopted = true;
    entry.removing = true;
    CHECK(textOf(indexOf({entry})) == kIndexWithATombstone);
}

TEST_CASE("each word of a class, a save effect and a state is written", "[addons][store]") {
    const auto wordAt = [](std::string_view key, const StoreEntry& entry) {
        return Json::parse(textOf(indexOf({entry})))
            .at("packages")
            .at(0)
            .at(std::string(key))
            .get<std::string>();
    };
    StoreEntry entry = smallestEntry();
    entry.labels.packageClass = PackageClass::Local;
    CHECK(wordAt("class", entry) == "local");
    entry.labels.packageClass = PackageClass::Shared;
    CHECK(wordAt("class", entry) == "shared");
    entry.labels.saveEffect = SaveEffect::None;
    CHECK(wordAt("save", entry) == "none");
    entry.labels.saveEffect = SaveEffect::Play;
    CHECK(wordAt("save", entry) == "play");
    entry.labels.saveEffect = SaveEffect::More;
    CHECK(wordAt("save", entry) == "more");
    entry.state = StoredState::Installed;
    CHECK(wordAt("state", entry) == "installed");
    entry.state = StoredState::Received;
    CHECK(wordAt("state", entry) == "received");
}

TEST_CASE("the keys stand in the order of the list's table, the carried ones last",
          "[addons][store]") {
    StoreEntry entry = entryWithEveryFact();
    entry.carried = {{.key = "zeta", .json = "1"}, {.key = "alpha", .json = "2"}};
    StoreIndexMemento index = indexOf({entry, smallestEntry()});
    index.entries.back().id.bytes.fill(1);
    index.carried = {{.key = "later", .json = "1"}, {.key = "agreed", .json = "2"}};
    const Json written = Json::parse(textOf(index));

    std::vector<std::string> ofTheIndex(StoreIndexKeys::kInOrder.begin(),
                                        StoreIndexKeys::kInOrder.end());
    ofTheIndex.insert(ofTheIndex.end(), {"later", "agreed"});
    CHECK(keysOf(written) == ofTheIndex);
    std::vector<std::string> ofAnEntry(StoreEntryKeys::kInOrder.begin(),
                                       StoreEntryKeys::kInOrder.end());
    CHECK(keysOf(written.at("packages").at(1)) == ofAnEntry);
    ofAnEntry.insert(ofAnEntry.end(), {"zeta", "alpha"});
    CHECK(keysOf(written.at("packages").at(0)) == ofAnEntry);
}

TEST_CASE("the entries stand in the player's order and are set as the JSON library sets them",
          "[addons][store]") {
    StoreIndexMemento index = indexOf({fullestEntry(2), fullestEntry(1), smallestEntry()});
    const std::string text = textOf(index);
    const Json written = Json::parse(text);
    CHECK(text == written.dump(2) + "\n");
    CHECK(written.at("packages").at(0).at("addon") == index.entries.at(0).addon.text());
    CHECK(written.at("packages").at(1).at("addon") == index.entries.at(1).addon.text());
    CHECK(written.at("packages").at(2).at("addon") == index.entries.at(2).addon.text());
}

TEST_CASE("the lowest game that the list asks for is kept", "[addons][store]") {
    StoreIndexMemento index;
    index.minGame = {2, 0, 65'535};
    CHECK(Json::parse(textOf(index)).at("minGame") == Json::array({2, 0, 65'535}));
}

TEST_CASE("carried members come back as they were and without spaces", "[addons][store]") {
    StoreEntry entry = smallestEntry();
    entry.carried = {{.key = "scriptsAllowed", .json = "false"}};
    StoreIndexMemento index = indexOf({entry});
    index.carried = {{.key = "agreed", .json = R"({"media":[1,2.5,{"b":null,"a":"x y"}]})"},
                     {.key = "a \"quoted\" key", .json = "[]"}};
    const std::string text = textOf(index);
    CHECK(text.contains("      \"preset\": {},\n      \"scriptsAllowed\": false\n    }\n  ],\n"));
    CHECK(text.ends_with(R"(  ],
  "agreed": {"media":[1,2.5,{"b":null,"a":"x y"}]},
  "a \"quoted\" key": []
}
)"));
}

TEST_CASE("a list with a value past its bound has no text", "[addons][store]") {
    StoreIndexMemento index = indexOf({smallestEntry()});
    REQUIRE(StoreIndexTextBuilder::build(index).has_value());
    index.entries.front().usedDay = StoreLimits::kLatestDay + 1;
    CHECK_FALSE(StoreIndexTextBuilder::build(index).has_value());
    index.entries.clear();
    index.carried = {{.key = "agreed", .json = "[1,"}};
    CHECK_FALSE(StoreIndexTextBuilder::build(index).has_value());
}

TEST_CASE("256 entries with every value at its longest stay below 2 MiB", "[addons][store]") {
    StoreIndexMemento index;
    for (usize number = 0; number < StoreLimits::kMostEntries; ++number) {
        index.entries.push_back(fullestEntry(static_cast<u8>(number)));
    }
    const std::string text = textOf(index);
    CAPTURE(text.size());
    CHECK(text.size() > 1'900'000);
    CHECK(text.size() <= StoreLimits::kMostIndexBytes);
    index.entries.push_back(smallestEntry());
    CHECK_FALSE(StoreIndexTextBuilder::build(index).has_value());
}

TEST_CASE("what a later game wrote does not grow when an entry is removed", "[addons][store]") {
    constexpr usize kCarriedBytes = 1'900'000;
    std::string numbers = "[0";
    while (numbers.size() < kCarriedBytes) {
        numbers += ",0";
    }
    numbers += "]";
    StoreEntry other = smallestEntry();
    other.id.bytes.fill(2);
    StoreIndexMemento index = indexOf({smallestEntry(), other});
    index.carried = {{.key = "later", .json = numbers}};
    const std::string before = textOf(index);
    REQUIRE(before.size() <= StoreLimits::kMostIndexBytes);

    index.entries.erase(index.entries.begin());
    const std::string after = textOf(index);
    CHECK(after.size() < before.size());
    CHECK(after.contains(numbers));
}
