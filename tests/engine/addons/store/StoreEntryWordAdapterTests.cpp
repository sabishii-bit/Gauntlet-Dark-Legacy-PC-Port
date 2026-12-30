#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Entries = std::vector<StoreEntry>;

StoreEntry entryOf(std::string_view addon, u8 firstOfId) {
    PackageId id;
    id.bytes.front() = firstOfId;
    id.bytes.back() = 0xAB;
    return {id, StoredAddonId::fromText(addon).value()};
}

StoreEntry removed(StoreEntry entry) {
    entry.removing = true;
    return entry;
}

std::string idOf(const StoreEntry& entry) {
    return packageIdText(entry.id);
}

EntryWordRefusal unknown() {
    return {.code = AddonCode::StoreUnknownPackage, .found = 0};
}

EntryWordRefusal ambiguous(usize found) {
    return {.code = AddonCode::StoreAmbiguousId, .found = found};
}

void checkPlace(const EntryPlace& answer, usize place) {
    REQUIRE(answer.has_value());
    CHECK(answer.value() == place);
}

void checkRefusal(const EntryPlace& answer, const EntryWordRefusal& refusal) {
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error() == refusal);
}

} // namespace

TEST_CASE("a whole package id names its entry, also beside another version of the add-on",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("walk", 2), entryOf("moon", 3)};
    for (usize place = 0; place < entries.size(); ++place) {
        CAPTURE(place);
        const std::string word = idOf(entries.at(place));
        checkPlace(StoreEntryWordAdapter::fromPackageId(entries, word), place);
        checkPlace(StoreEntryWordAdapter::fromPackageOrAddonId(entries, word), place);
    }
}

TEST_CASE("an add-on id names the only live entry that has it, installed or received",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1), entryOf("moon", 2), entryOf("walk-on", 3)};
    entries.at(0).state = StoredState::Installed;
    entries.at(1).state = StoredState::Received;
    checkPlace(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk"), 0);
    checkPlace(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "moon"), 1);
    checkPlace(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk-on"), 2);
}

TEST_CASE("an add-on id names nothing where only a package id is taken", "[addons][store]") {
    checkRefusal(StoreEntryWordAdapter::fromPackageId(Entries{entryOf("walk", 1)}, "walk"),
                 unknown());
}

TEST_CASE("a word that names no live entry is an unknown package", "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("moon", 2)};
    for (const std::string& word : {idOf(entryOf("walk", 9)), std::string("wal"),
                                    std::string("walks"), std::string("end"), std::string()}) {
        CAPTURE(word);
        checkRefusal(StoreEntryWordAdapter::fromPackageId(entries, word), unknown());
        checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, word), unknown());
        checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId({}, word), unknown());
    }
}

TEST_CASE("an add-on id that several live entries have is ambiguous, whichever is switched on",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1), entryOf("moon", 2), entryOf("walk", 3)};
    checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk"), ambiguous(2));

    entries.back().enabled = true;
    checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk"), ambiguous(2));

    entries.push_back(entryOf("walk", 4));
    checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk"), ambiguous(3));
}

TEST_CASE("an entry that is being removed is not found and makes no id ambiguous",
          "[addons][store]") {
    const Entries entries{removed(entryOf("walk", 1)), entryOf("walk", 2),
                          removed(entryOf("moon", 3))};
    checkPlace(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "walk"), 1);
    checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, "moon"), unknown());
    for (const usize place : {usize{0}, usize{2}}) {
        CAPTURE(place);
        const std::string word = idOf(entries.at(place));
        checkRefusal(StoreEntryWordAdapter::fromPackageId(entries, word), unknown());
        checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, word), unknown());
    }
}

TEST_CASE("no name of a file and no cut or differently written id names an entry",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 0xCD)};
    const StoreEntry& entry = entries.front();
    const std::string whole = idOf(entry);
    const std::string file =
        StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id));
    std::string inCapitals = whole;
    inCapitals.replace(0, 2, "CD");
    REQUIRE(whole.starts_with("cd"));
    for (const std::string& word :
         {file, "packages/" + file, file.substr(0, file.size() - kPackageSuffix.size()),
          whole.substr(0, StoreLimits::kPackageNameDigits), whole.substr(0, whole.size() - 1),
          whole + "0", inCapitals, std::string("Walk"), std::string("walk ")}) {
        CAPTURE(word);
        checkRefusal(StoreEntryWordAdapter::fromPackageId(entries, word), unknown());
        checkRefusal(StoreEntryWordAdapter::fromPackageOrAddonId(entries, word), unknown());
    }
}
