#include <array>
#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

StoreEntry soundEntry(std::string_view addon = "walk", u8 firstOfId = 1) {
    PackageId id;
    id.bytes.at(0) = firstOfId;
    StoreEntry entry(id, StoredAddonId::fromText(addon).value());
    entry.labels.api = 1;
    entry.labels.title = "Walk";
    entry.intakeRevision = 1;
    entry.fileBytes = 1;
    return entry;
}

using Change = std::function<void(StoreEntry&)>;

bool isSoundAfter(const Change& change) {
    StoreEntry entry = soundEntry();
    REQUIRE(entry.keepsItsLimits());
    change(entry);
    return entry.keepsItsLimits();
}

std::string nameAt(usize number) {
    return "n" + std::to_string(number);
}

std::vector<std::string> kindsOf(usize count) {
    std::vector<std::string> kinds;
    for (usize number = 0; number < count; ++number) {
        kinds.push_back(nameAt(100 + number));
    }
    return kinds;
}

std::vector<StoredSetting> settingsOf(usize count) {
    std::vector<StoredSetting> settings;
    for (usize number = 0; number < count; ++number) {
        settings.push_back({.name = nameAt(number), .value = true});
    }
    return settings;
}

std::vector<StoredPresetField> presetOf(usize count) {
    std::vector<StoredPresetField> preset;
    for (usize number = 0; number < count; ++number) {
        preset.push_back({.name = nameAt(number), .value = true});
    }
    return preset;
}

bool isWellFormedToTheReader(std::string_view name) {
    const std::vector<u8> bytes(name.begin(), name.end());
    return isWellFormedName(WrittenText(CheckedBytesProxy(bytes), name.size()));
}

struct NamePlace {
    std::string_view place;
    void (*put)(StoreEntry&, std::string);
};

constexpr std::array kNamePlaces{
    NamePlace{"a kind",
              [](StoreEntry& entry, std::string name) { entry.labels.kinds = {std::move(name)}; }},
    NamePlace{"a setting",
              [](StoreEntry& entry, std::string name) {
                  entry.settings = {{.name = std::move(name), .value = 1}};
              }},
    NamePlace{"the choice of a setting",
              [](StoreEntry& entry, std::string name) {
                  entry.settings = {{.name = "pace", .value = std::move(name)}};
              }},
    NamePlace{"a field of a preset",
              [](StoreEntry& entry, std::string name) {
                  entry.labels.preset = {{.name = std::move(name), .value = true}};
              }},
    NamePlace{"the word of a preset", [](StoreEntry& entry, std::string name) {
                  entry.labels.preset = {{.name = "camera", .value = std::move(name)}};
              }}};

struct TextPlace {
    std::string_view place;
    std::string StoredLabels::*text;
    usize longest;
    bool mayBeEmpty;
};

constexpr std::array kTextPlaces{TextPlace{"title", &StoredLabels::title, 48, false},
                                 TextPlace{"author", &StoredLabels::author, 48, true},
                                 TextPlace{"summary", &StoredLabels::summary, 160, true},
                                 TextPlace{"license", &StoredLabels::license, 32, true}};

struct CodePlace {
    std::string_view place;
    std::string StoreEntry::*code;
};

constexpr std::array kCodePlaces{CodePlace{"problem", &StoreEntry::problem},
                                 CodePlace{"lastRun", &StoreEntry::lastRun}};

constexpr u32 kEveryByte = 256;

VersionNumbers versionOfTheTree() {
    std::istringstream text(GDL_VERSION);
    VersionNumbers version{};
    char separator = '.';
    text >> version.at(0) >> separator >> version.at(1) >> separator >> version.at(2);
    REQUIRE_FALSE(text.fail());
    return version;
}

} // namespace

TEST_CASE("a new list of add-ons is empty and asks for the first game with a store",
          "[addons][store]") {
    const StoreIndexMemento index;
    CHECK(index.keepsItsLimits());
    CHECK(index.entries.empty());
    CHECK(index.carried.empty());
    CHECK(index.minGame == VersionNumbers{1, 1, 3});
}

TEST_CASE("this game may read the list of add-ons that it writes", "[addons][store]") {
    CHECK(kFirstGameWithAStore <= versionOfTheTree());
}

TEST_CASE("a new entry is received, switched off and no tombstone", "[addons][store]") {
    const StoreEntry entry(PackageId{}, StoredAddonId::fromText("walk").value());
    CHECK(entry.state == StoredState::Received);
    CHECK_FALSE(entry.enabled);
    CHECK_FALSE(entry.adopted);
    CHECK_FALSE(entry.removing);
}

TEST_CASE("each name of an entry follows the rule of the package reader", "[addons][store]") {
    for (const NamePlace& at : kNamePlaces) {
        CAPTURE(at.place);
        const auto agrees = [&](const std::string& name) {
            return isSoundAfter([&](StoreEntry& entry) { at.put(entry, name); }) ==
                   isWellFormedToTheReader(name);
        };
        for (usize place = 0; place < 3; ++place) {
            for (u32 value = 0; value < kEveryByte; ++value) {
                CAPTURE(place, value);
                std::string name = "abc";
                name.at(place) = static_cast<char>(value);
                CHECK(agrees(name));
            }
        }
        for (usize length = 0; length <= 34; ++length) {
            CAPTURE(length);
            CHECK(agrees(std::string(length, 'a')));
        }
    }
}

TEST_CASE("each text of an entry has printable characters and its own length", "[addons][store]") {
    for (const TextPlace& at : kTextPlaces) {
        CAPTURE(at.place);
        const auto isSound = [&](const std::string& text) {
            return isSoundAfter([&](StoreEntry& entry) { entry.labels.*at.text = text; });
        };
        CHECK(isSound("") == at.mayBeEmpty);
        CHECK(isSound("x"));
        CHECK(isSound(std::string(at.longest, '"')));
        CHECK_FALSE(isSound(std::string(at.longest + 1, 'x')));
        for (u32 value = 0; value < kEveryByte; ++value) {
            CAPTURE(value);
            CHECK(isSound(std::string(1, static_cast<char>(value))) ==
                  (value >= 0x20 && value <= 0x7E));
        }
    }
}

TEST_CASE("each code of an entry has at most 64 characters of the codes", "[addons][store]") {
    constexpr std::string_view kCodeCharacters = "abcdefghijklmnopqrstuvwxyz0123456789.-";
    for (const CodePlace& at : kCodePlaces) {
        CAPTURE(at.place);
        const auto isSound = [&](const std::string& code) {
            return isSoundAfter([&](StoreEntry& entry) { entry.*at.code = code; });
        };
        CHECK(isSound(""));
        CHECK(isSound("package.not-local"));
        CHECK(isSound(std::string(64, 'a')));
        CHECK_FALSE(isSound(std::string(65, 'a')));
        for (u32 value = 0; value < kEveryByte; ++value) {
            CAPTURE(value);
            const auto character = static_cast<char>(value);
            CHECK(isSound(std::string(1, character)) == kCodeCharacters.contains(character));
        }
    }
}

TEST_CASE("the kinds of an entry are sorted, each once and at most 64", "[addons][store]") {
    const auto isSound = [](const std::vector<std::string>& kinds) {
        return isSoundAfter([&](StoreEntry& entry) { entry.labels.kinds = kinds; });
    };
    CHECK(isSound({}));
    CHECK(isSound({"a-kind-of-a-later-game", "room-preset", "stage-list"}));
    CHECK_FALSE(isSound({"stage-list", "room-preset"}));
    CHECK_FALSE(isSound({"stage-list", "stage-list"}));
    CHECK(isSound(kindsOf(64)));
    CHECK_FALSE(isSound(kindsOf(65)));
}

TEST_CASE("an entry has at most 32 settings and names none twice", "[addons][store]") {
    const auto isSound = [](const std::vector<StoredSetting>& settings) {
        return isSoundAfter([&](StoreEntry& entry) { entry.settings = settings; });
    };
    CHECK(isSound(settingsOf(32)));
    CHECK_FALSE(isSound(settingsOf(33)));
    CHECK(isSound({{.name = "pace", .value = std::numeric_limits<s32>::min()},
                   {.name = "banner", .value = false}}));
    CHECK_FALSE(isSound({{.name = "pace", .value = 1},
                         {.name = "banner", .value = false},
                         {.name = "pace", .value = 2}}));
}

TEST_CASE("the preset of an entry has at most 12 fields and names none twice", "[addons][store]") {
    const auto isSound = [](const std::vector<StoredPresetField>& preset) {
        return isSoundAfter([&](StoreEntry& entry) { entry.labels.preset = preset; });
    };
    CHECK(isSound({}));
    CHECK(isSound(presetOf(12)));
    CHECK_FALSE(isSound(presetOf(13)));
    CHECK_FALSE(isSound({{.name = "camera", .value = "far"},
                         {.name = "auto-aim", .value = false},
                         {.name = "camera", .value = "near"}}));
}

TEST_CASE("the numbers of an entry stay inside their bounds", "[addons][store]") {
    CHECK_FALSE(isSoundAfter([](StoreEntry& entry) { entry.labels.api = 0; }));
    CHECK(isSoundAfter([](StoreEntry& entry) { entry.labels.api = 65'535; }));
    CHECK_FALSE(isSoundAfter([](StoreEntry& entry) { entry.fileBytes = 0; }));
    CHECK(isSoundAfter([](StoreEntry& entry) { entry.fileBytes = 268'435'456; }));
    CHECK_FALSE(isSoundAfter([](StoreEntry& entry) { entry.fileBytes = 268'435'457; }));
    for (u32 StoreEntry::*const day : {&StoreEntry::addedDay, &StoreEntry::usedDay}) {
        CHECK(isSoundAfter([&](StoreEntry& entry) { entry.*day = 999'999; }));
        CHECK_FALSE(isSoundAfter([&](StoreEntry& entry) { entry.*day = 1'000'000; }));
    }
}

TEST_CASE("the marks of an entry fit each other", "[addons][store]") {
    for (const StoredState state : {StoredState::Installed, StoredState::Received}) {
        for (const bool enabled : {false, true}) {
            for (const bool adopted : {false, true}) {
                for (const bool removing : {false, true}) {
                    CAPTURE(state == StoredState::Received, enabled, adopted, removing);
                    const bool isSound = isSoundAfter([&](StoreEntry& entry) {
                        entry.state = state;
                        entry.enabled = enabled;
                        entry.adopted = adopted;
                        entry.removing = removing;
                    });
                    CHECK(isSound == ((!enabled || !removing) &&
                                      (!adopted || state == StoredState::Received)));
                }
            }
        }
    }
}

TEST_CASE("a carried member has a key of its own and sound JSON without a space",
          "[addons][store]") {
    const auto isSound = [](const std::vector<CarriedMember>& carried) {
        StoreIndexMemento index;
        index.carried = carried;
        const bool atTheTop = index.keepsItsLimits();
        const bool inAnEntry = isSoundAfter([&](StoreEntry& entry) { entry.carried = carried; });
        CHECK(atTheTop == inAnEntry);
        return atTheTop;
    };
    CHECK(isSound({{.key = "agreed", .json = R"({"media":[1,-2.5,"a b\" c",null]})"},
                   {.key = "Another key \xC3\xA9", .json = "\"\xC3\xA9\""},
                   {.key = "folder", .json = R"(["C:\\ x\\",1])"},
                   {.key = "", .json = "[]"}}));
    CHECK_FALSE(isSound({{.key = "agreed", .json = "1"}, {.key = "agreed", .json = "2"}}));
    CHECK_FALSE(isSound({{.key = "not\xFFsound", .json = "1"}}));
    for (const std::string_view json :
         {"", " 1", "1 ", "[1, 2]", R"({"a": 1})", "[1,\n2]", "[1,2", R"(1,"b":2)", "1}",
          R"("open)", R"("a\" 1)", R"(["a\\", 1])", "/**/1", "\xEF\xBB\xBF[1]", "\"\xFF\"",
          "nul"}) {
        CAPTURE(json);
        CHECK_FALSE(isSound({{.key = "agreed", .json = std::string(json)}}));
    }
    using namespace std::string_literals;
    CHECK_FALSE(isSound({{.key = "agreed", .json = "1\0"s}}));
}

TEST_CASE("no carried member takes the place of a known one", "[addons][store]") {
    for (const std::string_view key : StoreIndexKeys::kInOrder) {
        CAPTURE(key);
        StoreIndexMemento index;
        index.carried = {{.key = std::string(key), .json = "1"}};
        CHECK_FALSE(index.keepsItsLimits());
    }
    for (const std::string_view key : StoreEntryKeys::kInOrder) {
        CAPTURE(key);
        CHECK_FALSE(isSoundAfter(
            [&](StoreEntry& entry) { entry.carried = {{.key = std::string(key), .json = "1"}}; }));
    }
}

TEST_CASE("the list holds at most 256 entries, tombstones with them", "[addons][store]") {
    StoreIndexMemento index;
    for (u32 number = 0; number < 256; ++number) {
        StoreEntry entry = soundEntry("walk", static_cast<u8>(number));
        entry.removing = number % 2 == 0;
        index.entries.push_back(entry);
    }
    CHECK(index.keepsItsLimits());
    StoreEntry oneMore = soundEntry("walk", 0);
    oneMore.id.bytes.back() = 1;
    oneMore.removing = true;
    index.entries.push_back(oneMore);
    CHECK_FALSE(index.keepsItsLimits());
    index.entries.erase(index.entries.begin());
    CHECK(index.keepsItsLimits());
}

TEST_CASE("the list is sound only when each of its entries is", "[addons][store]") {
    StoreIndexMemento index;
    index.entries = {soundEntry("walk", 1), soundEntry("run", 2)};
    REQUIRE(index.keepsItsLimits());
    index.entries.back().fileBytes = 0;
    CHECK_FALSE(index.keepsItsLimits());
}

TEST_CASE("the list holds a package once", "[addons][store]") {
    StoreIndexMemento index;
    index.entries = {soundEntry("walk", 1), soundEntry("run", 2), soundEntry("walk", 1)};
    CHECK_FALSE(index.keepsItsLimits());
    index.entries.back().id.bytes.back() = 1;
    CHECK(index.keepsItsLimits());
}

TEST_CASE("of one add-on at most one version is switched on", "[addons][store]") {
    StoreIndexMemento index;
    index.entries = {soundEntry("walk", 1), soundEntry("run", 2), soundEntry("walk", 3)};
    index.entries.at(0).enabled = true;
    index.entries.at(1).enabled = true;
    CHECK(index.keepsItsLimits());
    index.entries.at(2).enabled = true;
    CHECK_FALSE(index.keepsItsLimits());
}
