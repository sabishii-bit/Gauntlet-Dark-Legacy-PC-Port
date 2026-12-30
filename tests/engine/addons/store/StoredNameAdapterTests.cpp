#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

constexpr std::string_view kDigits = "0123456789abcdef";
constexpr std::string_view kIdCharacters = "abcdefghijklmnopqrstuvwxyz0123456789-";
constexpr std::string_view kWalk = "walk-0ab19f00000000f7.gwad";
constexpr std::string_view kArrival = "0ab19f00000000f7.part";
constexpr std::string_view kLongestId = "a-very-long-add-on-id-of-thirty2";

StoredAddonId addonId(std::string_view text) {
    const std::optional<StoredAddonId> id = StoredAddonId::fromText(text);
    REQUIRE(id.has_value());
    return id.value();
}

PackageId packageId() {
    PackageId id;
    id.bytes.fill(0x55);
    std::ranges::copy(std::array<u8, 8>{0x0A, 0xB1, 0x9F, 0, 0, 0, 0, 0xF7}, id.bytes.begin());
    return id;
}

std::string nameOf(std::string_view addon) {
    return StoredNameAdapter::textOf(StoredNameAdapter::packageName(addonId(addon), packageId()));
}

bool isPackageName(std::string_view name) {
    return StoredNameAdapter::packageNameFrom(name).has_value();
}

bool isArrivalName(std::string_view name) {
    return StoredNameAdapter::arrivalNameFrom(name).has_value();
}

bool isSoundToTheReader(std::string_view id) {
    const std::vector<u8> bytes(id.begin(), id.end());
    const std::optional<AddonWord> fault =
        addonIdFault(WrittenText(CheckedBytesProxy(bytes), id.size()));
    return !fault.has_value() || fault == AddonWord::Reserved;
}

std::string withCharacter(std::string_view name, usize place, u32 value) {
    std::string changed(name);
    changed.at(place) = static_cast<char>(value);
    return changed;
}

} // namespace

TEST_CASE("a stored package is named after its add-on and the first digits of its id",
          "[addons][store]") {
    CHECK(nameOf("walk") == kWalk);
    CHECK(nameOf("con") == "con-0ab19f00000000f7.gwad");
}

TEST_CASE("a stored name gives back the add-on and the digits that made it", "[addons][store]") {
    for (const std::string_view addon :
         {std::string_view("abc"), std::string_view("walk"),
          std::string_view("walk-0123456789abcdef"), std::string_view("w--"), kLongestId}) {
        CAPTURE(addon);
        const StoredPackageName name = StoredNameAdapter::packageName(addonId(addon), packageId());
        CHECK(name.addon.text() == addon);
        CHECK(StoredNameAdapter::packageNameFrom(StoredNameAdapter::textOf(name)) == name);
    }
}

TEST_CASE("only the first eight bytes of a package id stand in its stored name",
          "[addons][store]") {
    const StoredPackageName name = StoredNameAdapter::packageName(addonId("walk"), packageId());
    for (usize place = 0; place < packageId().bytes.size(); ++place) {
        CAPTURE(place);
        PackageId other = packageId();
        other.bytes.at(place) ^= 1U;
        const bool same = StoredNameAdapter::packageName(addonId("walk"), other) == name;
        CHECK(same == (place >= 8));
    }
}

TEST_CASE("a stored name has 25 to 54 characters", "[addons][store]") {
    CHECK(nameOf("abc").size() == 25);
    CHECK(nameOf(kLongestId).size() == 54);
    CHECK(isPackageName("abc-0ab19f00000000f7.gwad"));
    CHECK_FALSE(isPackageName("ab-0ab19f00000000f7.gwad"));
    CHECK(isPackageName(std::string(32, 'a') + "-0ab19f00000000f7.gwad"));
    CHECK_FALSE(isPackageName(std::string(33, 'a') + "-0ab19f00000000f7.gwad"));
}

TEST_CASE("a name that nearly is a stored name is none", "[addons][store]") {
    REQUIRE(isPackageName(kWalk));
    for (const std::string_view name : {"",
                                        ".gwad",
                                        "-0ab19f00000000f7.gwad",
                                        "0ab19f00000000f7.gwad",
                                        "walk.gwad",
                                        "walk-0ab19f00000000f.gwad",
                                        "walk-0ab19f00000000f77.gwad",
                                        "walk0ab19f00000000f7.gwad",
                                        "walk_0ab19f00000000f7.gwad",
                                        "walk-0ab19f00000000f7",
                                        "walk-0ab19f00000000f7.gwa",
                                        "walk-0ab19f00000000f7.wad",
                                        "walk-0ab19f00000000f7.part",
                                        "walk-0ab19f00000000f7.GWAD",
                                        "walk-0ab19f00000000f7.gwad.part",
                                        "walk-0ab19f00000000f7.gwad ",
                                        "walk-0ab19f00000000f7 (1).gwad",
                                        "WALK-0ab19f00000000f7.gwad",
                                        "walk-0AB19F00000000F7.gwad",
                                        "4walk-0ab19f00000000f7.gwad",
                                        "-walk-0ab19f00000000f7.gwad",
                                        "../walk-0ab19f00000000f7.gwad",
                                        "packages/walk-0ab19f00000000f7.gwad",
                                        "walk\\me-0ab19f00000000f7.gwad",
                                        "0ab19f00000000f7.part",
                                        "index.json",
                                        "lock"}) {
        CAPTURE(name);
        CHECK_FALSE(isPackageName(name));
    }
}

TEST_CASE("each place of a stored name takes the characters of its part and no other",
          "[addons][store]") {
    constexpr usize kIdLength = 4;
    for (usize place = 0; place < kWalk.size(); ++place) {
        for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
            CAPTURE(place, value);
            const char character = static_cast<char>(value);
            bool allowed = character == kWalk.at(place);
            if (place == 0) {
                allowed = character >= 'a' && character <= 'z';
            } else if (place < kIdLength) {
                allowed = kIdCharacters.contains(character);
            } else if (place > kIdLength && place < kWalk.size() - kPackageSuffix.size()) {
                allowed = kDigits.contains(character);
            }
            CHECK(isPackageName(withCharacter(kWalk, place, value)) == allowed);
        }
    }
}

TEST_CASE("an add-on id that is reserved for new packages is still read in a stored name",
          "[addons][store]") {
    CHECK(isPackageName("end-0ab19f00000000f7.gwad"));
    for (const std::string_view reserved : kReservedAddonIds) {
        CAPTURE(reserved);
        CHECK(StoredAddonId::fromText(reserved).has_value() == (reserved.size() >= 3));
    }
}

TEST_CASE(
    "the store and the reader of packages take the same add-on ids, but for the reserved ones",
    "[addons][store]") {
    std::vector<std::string> ids(kReservedAddonIds.begin(), kReservedAddonIds.end());
    for (usize length = 0; length <= 34; ++length) {
        ids.emplace_back(length, 'a');
    }
    for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
        for (usize place = 0; place < 3; ++place) {
            ids.push_back(withCharacter("abc", place, value));
        }
    }
    for (const std::string& id : ids) {
        CAPTURE(id);
        CHECK(StoredAddonId::fromText(id).has_value() == isSoundToTheReader(id));
    }
}

TEST_CASE("an arriving file is named by its drawn digits, there and back", "[addons][store]") {
    const ArrivalName name{.drawn = {0x0A, 0xB1, 0x9F, 0, 0, 0, 0, 0xF7}};
    CHECK(StoredNameAdapter::textOf(name) == kArrival);
    CHECK(StoredNameAdapter::arrivalNameFrom(kArrival) == name);
}

TEST_CASE("a name that nearly is an arriving file's name is none", "[addons][store]") {
    REQUIRE(isArrivalName(kArrival));
    for (const std::string_view name :
         {"", ".part", "0ab19f00000000f.part", "0ab19f00000000f77.part", "0AB19F00000000F7.part",
          "0ab19f00000000f7.PART", "0ab19f00000000f7", "0ab19f00000000f7.gwad",
          "0ab19f00000000f7.part ", "0ab19f00000000g7.part", "walk-0ab19f00000000f7.part",
          "../0ab19f00000000f7.part", "index.json.new"}) {
        CAPTURE(name);
        CHECK_FALSE(isArrivalName(name));
    }
}

TEST_CASE("the folders and the files at the root have their fixed names", "[addons][store]") {
    CHECK(StoredNameAdapter::textOf(StoreFolder::Packages) == "packages");
    CHECK(StoredNameAdapter::textOf(StoreFolder::Received) == "received");
    CHECK(StoredNameAdapter::textOf(StoreFolder::Incoming) == "incoming");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::Lock) == "lock");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::Index) == "index.json");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::PendingIndex) == "index.json.new");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::EarlierIndex) == "index.json.previous");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::PendingEarlierIndex) ==
          "index.json.previous.new");
    CHECK(StoredNameAdapter::textOf(StoreRootFile::DamagedIndex) == "index.json.damaged");
}

TEST_CASE("no name of the store passes the longest path below its root", "[addons][store]") {
    constexpr usize kSeparators = 2;
    for (const StoreFolder folder : {StoreFolder::Packages, StoreFolder::Received}) {
        CHECK(StoredNameAdapter::textOf(folder).size() + nameOf(kLongestId).size() + kSeparators ==
              StoreLimits::kLongestPathBelowRoot);
    }
    CHECK(StoredNameAdapter::textOf(StoreFolder::Incoming).size() + kArrival.size() + kSeparators <=
          StoreLimits::kLongestPathBelowRoot);
}
