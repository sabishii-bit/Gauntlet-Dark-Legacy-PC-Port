#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/SettingInheritanceBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Settings = std::vector<StoredSetting>;

const PackageManifest& manifest() {
    static const test::ManifestReading kReading = test::BuiltManifestFacade::read(
        R"({"format":1,"id":"walk","version":[2,0,0],"api":1,"draft":1,"title":"T",)"
        R"("uses":[],"provides":[{"kind":"stage-list","name":"walkers","list":)"
        R"("shared/stages.json"}],"settings":[)"
        R"({"name":"dark","scope":"player","type":"boolean","default":true},)"
        R"({"name":"crowd","scope":"room","type":"integer","min":0,"max":9,"default":2},)"
        R"({"name":"pace","scope":"room","type":"choice","choices":["fast","even"],)"
        R"("default":"even"}]})");
    REQUIRE_FALSE(kReading.refusal.has_value());
    return kReading.manifest;
}

StoreEntry entryOf(std::string_view addon, u8 firstOfId, const VersionNumbers& version,
                   Settings settings) {
    PackageId id;
    id.bytes.at(0) = firstOfId;
    StoreEntry entry(id, StoredAddonId::fromText(addon).value());
    entry.labels.api = 1;
    entry.labels.title = "Walk";
    entry.labels.version = version;
    entry.intakeRevision = 1;
    entry.fileBytes = 1;
    entry.state = StoredState::Installed;
    entry.settings = std::move(settings);
    REQUIRE(entry.keepsItsLimits());
    return entry;
}

StoreEntry crowdOf(s32 crowd, u8 firstOfId, const VersionNumbers& version = {1, 0, 0}) {
    return entryOf("walk", firstOfId, version, {{"crowd", crowd}});
}

StoreEntry arriving(Settings settings = {}) {
    return entryOf("walk", 200, {2, 0, 0}, std::move(settings));
}

Settings settingsFrom(const std::vector<StoreEntry>& listed, const StoreEntry& entry = arriving()) {
    return SettingInheritanceBuilder::build(manifest(), entry, listed);
}

} // namespace

TEST_CASE("a new version takes over the values that fit it and leaves the others",
          "[addons][store]") {
    const std::vector<StoreEntry> listed{entryOf(
        "walk", 1, {1, 0, 0}, {{"pace", "fast"}, {"gone", 3}, {"crowd", 10}, {"dark", false}})};
    CHECK(settingsFrom(listed) == Settings{{"dark", false}, {"pace", "fast"}});
}

TEST_CASE("a value of another type or a choice that is no longer offered is not taken over",
          "[addons][store]") {
    CHECK(settingsFrom(
              {entryOf("walk", 1, {1, 0, 0}, {{"dark", 1}, {"crowd", "even"}, {"pace", "slow"}})})
              .empty());
}

TEST_CASE("a new version without an earlier one starts from its defaults", "[addons][store]") {
    CHECK(settingsFrom({}).empty());
    CHECK(settingsFrom({entryOf("walk", 1, {1, 0, 0}, {})}).empty());
}

TEST_CASE("only another live and installed version of the same add-on gives its values",
          "[addons][store]") {
    const std::vector<std::pair<std::string_view, std::function<StoreEntry()>>> strangers{
        {"another add-on", [] { return entryOf("walks", 1, {1, 0, 0}, {{"crowd", 5}}); }},
        {"a received one",
         [] {
             StoreEntry entry = crowdOf(5, 1);
             entry.state = StoredState::Received;
             entry.enabled = true;
             return entry;
         }},
        {"a tombstone",
         [] {
             StoreEntry entry = crowdOf(5, 1);
             entry.removing = true;
             return entry;
         }},
        {"the package itself", [] { return crowdOf(5, 200, {2, 0, 0}); }},
    };
    for (const auto& [stranger, make] : strangers) {
        CAPTURE(stranger);
        CHECK(settingsFrom({make()}).empty());
        CHECK(settingsFrom({crowdOf(4, 2, {0, 1, 0}), make()}) == Settings{{"crowd", 4}});
    }
}

TEST_CASE("the version that is switched on gives its values before a higher one",
          "[addons][store]") {
    StoreEntry switchedOn = crowdOf(1, 1, {1, 0, 0});
    switchedOn.enabled = true;
    StoreEntry higher = crowdOf(2, 2, {1, 9, 0});
    higher.addedDay = 9;
    CHECK(settingsFrom({switchedOn, higher}) == Settings{{"crowd", 1}});
    CHECK(settingsFrom({higher, switchedOn}) == Settings{{"crowd", 1}});
}

TEST_CASE("without one that is switched on the highest version gives its values",
          "[addons][store]") {
    StoreEntry lower = crowdOf(1, 1, {1, 9, 9});
    lower.addedDay = 9;
    const StoreEntry higher = crowdOf(2, 2, {1, 10, 0});
    CHECK(settingsFrom({lower, higher}) == Settings{{"crowd", 2}});
    CHECK(settingsFrom({higher, lower}) == Settings{{"crowd", 2}});
}

TEST_CASE("of equal versions the one added last gives its values, then the later in the list",
          "[addons][store]") {
    StoreEntry older = crowdOf(1, 1);
    older.addedDay = 8;
    StoreEntry newer = crowdOf(2, 2);
    newer.addedDay = 9;
    CHECK(settingsFrom({older, newer}) == Settings{{"crowd", 2}});
    CHECK(settingsFrom({newer, older}) == Settings{{"crowd", 2}});

    older.addedDay = newer.addedDay;
    CHECK(settingsFrom({older, newer}) == Settings{{"crowd", 2}});
    CHECK(settingsFrom({newer, older}) == Settings{{"crowd", 1}});
}

TEST_CASE("one version gives all the values, and a second one fills no gap", "[addons][store]") {
    const std::vector<StoreEntry> listed{entryOf("walk", 1, {1, 0, 0}, {{"dark", false}}),
                                         crowdOf(7, 2, {1, 1, 0})};
    CHECK(settingsFrom(listed) == Settings{{"crowd", 7}});
}

TEST_CASE("a package with values of its own takes over only those it has none for",
          "[addons][store]") {
    const std::vector<StoreEntry> listed{
        entryOf("walk", 1, {1, 0, 0}, {{"dark", false}, {"crowd", 3}, {"pace", "fast"}})};
    CHECK(settingsFrom(listed, arriving({{"old", 1}, {"crowd", 8}})) ==
          Settings{{"old", 1}, {"crowd", 8}, {"dark", false}, {"pace", "fast"}});
}

TEST_CASE("an own value that does not fit stays and is not replaced", "[addons][store]") {
    CHECK(settingsFrom({crowdOf(3, 1)}, arriving({{"crowd", 99}})) == Settings{{"crowd", 99}});
}

TEST_CASE("values are taken over only as far as the entry has room for them", "[addons][store]") {
    Settings own;
    while (own.size() + 1 < StoreLimits::kMostEntrySettings) {
        own.push_back({"n" + std::to_string(own.size()), true});
    }
    StoreEntry entry = arriving(own);
    entry.settings =
        settingsFrom({entryOf("walk", 1, {1, 0, 0}, {{"dark", false}, {"crowd", 3}})}, entry);
    own.push_back({"dark", false});
    CHECK(entry.settings == own);
    CHECK(entry.keepsItsLimits());
}
