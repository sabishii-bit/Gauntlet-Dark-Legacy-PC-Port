#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"
#include "game/addons/GameIntakeFacade.h"

using namespace gdl;
using test::FolderSnapshotBuilder;
using test::HostileFolderBuilder;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreFolderBuilder;

namespace {

constexpr VersionNumbers kGame{1, 2, 0};

std::vector<std::string> namesBelow(const std::filesystem::path& root) {
    std::vector<std::string> names;
    for (const test::SnapshotEntry& entry : FolderSnapshotBuilder::build(root).entries) {
        names.push_back(paths::genericUtf8(entry.name));
    }
    return names;
}

SampleEntry fullEntry() {
    SampleEntry entry(SamplePackage::of("lantern", 7));
    entry.state = "received";
    entry.enabled = true;
    entry.adopted = true;
    entry.added = 20'000;
    entry.used = 20'001;
    entry.settings = {{.name = "pace", .json = "3"}, {.name = "mood", .json = R"("dark")"}};
    entry.problem = "package.missing";
    entry.lastRun = "package.changed";
    entry.carried = {{.name = "later", .json = R"({"a":[1,2]})"}};
    return entry;
}

} // namespace

TEST_CASE("a store for a test has the names of a real one", "[addons][store]") {
    const HostileFolderBuilder scratch("store-builder");
    const std::filesystem::path root = scratch.path() / "store";
    const SamplePackage on = SamplePackage::of("lantern");
    const SamplePackage off = SamplePackage::of("walk");
    const SamplePackage arrived = SamplePackage::of("arrived");
    const SamplePackage removed = SamplePackage::of("removed");
    StoreFolderBuilder(root)
        .switchedOn(on)
        .installed(off)
        .received(arrived)
        .tombstone(removed)
        .earlierEntry(SampleEntry(off))
        .file("packages/notes.txt", "mine")
        .build();

    std::vector<std::string> expected{"incoming",
                                      "index.json",
                                      "index.json.previous",
                                      "lock",
                                      "packages",
                                      "packages/notes.txt",
                                      "packages/" + on.fileName(),
                                      "packages/" + off.fileName(),
                                      "packages/" + removed.fileName(),
                                      "received",
                                      "received/" + arrived.fileName()};
    std::vector<std::string> found = namesBelow(root);
    std::ranges::sort(expected);
    std::ranges::sort(found);
    CHECK(found == expected);
    CHECK(readFile(root / "packages" / on.fileName()) == on.bytes);
    CHECK(readTextFile(root / "lock").empty());
    CHECK(readTextFile(root / "packages/notes.txt") == "mine");

    const IndexReading reading =
        StoreIndexReadBuilder::build(readTextFile(root / "index.json"), kGame, test::kSampleDay);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    CHECK(reading.dropped == 0);
    REQUIRE(reading.index.entries.size() == 4);
    CHECK(reading.index.entries.at(0).enabled);
    CHECK_FALSE(reading.index.entries.at(1).enabled);
    CHECK(reading.index.entries.at(2).state == StoredState::Received);
    CHECK(reading.index.entries.at(3).removing);
    const IndexReading earlier = StoreIndexReadBuilder::build(
        readTextFile(root / "index.json.previous"), kGame, test::kSampleDay);
    REQUIRE(earlier.index.entries.size() == 1);
    CHECK(earlier.index.entries.at(0).addon.text() == "walk");
}

TEST_CASE("the text that the tests write is the text of the store's own writer",
          "[addons][store]") {
    const std::vector<std::vector<SampleEntry>> lists{
        {},
        {SampleEntry(SamplePackage::of("walk"))},
        {SampleEntry(SamplePackage::of("walk")), fullEntry()}};
    for (const std::vector<SampleEntry>& entries : lists) {
        const std::string text = StoreFolderBuilder::indexText(entries);
        const IndexReading reading = StoreIndexReadBuilder::build(text, kGame, test::kSampleDay);
        REQUIRE(reading.verdict == IndexVerdict::Sound);
        CHECK(reading.dropped == 0);
        CHECK(reading.index.entries.size() == entries.size());
        CHECK(StoreIndexTextBuilder::build(reading.index) == text);
    }
}

TEST_CASE("each member that a test gives an entry is read back by the store", "[addons][store]") {
    const std::vector<SampleEntry> entries{fullEntry()};
    const IndexReading reading = StoreIndexReadBuilder::build(
        StoreFolderBuilder::indexText(entries), kGame, test::kSampleDay);
    REQUIRE(reading.index.entries.size() == 1);
    const StoreEntry& entry = reading.index.entries.front();
    CHECK(entry.addon.text() == "lantern");
    CHECK(entry.labels.version == VersionNumbers{1, 0, 7});
    CHECK(entry.state == StoredState::Received);
    CHECK(entry.enabled);
    CHECK(entry.adopted);
    CHECK_FALSE(entry.removing);
    CHECK(entry.addedDay == 20'000);
    CHECK(entry.usedDay == 20'001);
    CHECK(entry.settings == std::vector<StoredSetting>{{.name = "pace", .value = 3},
                                                       {.name = "mood", .value = "dark"}});
    CHECK(entry.problem == "package.missing");
    CHECK(entry.lastRun == "package.changed");
    CHECK(entry.carried == std::vector<CarriedMember>{{.key = "later", .json = R"({"a":[1,2]})"}});
}

TEST_CASE("a sample package is one that the game takes in, under its own name and labels",
          "[addons][store]") {
    const SamplePackage package = SamplePackage::of("lantern", 7);
    game::GameIntakeFacade game("1.2.0");
    PackageMemoryAdapter source(package.bytes);
    const IntakeResult result = PackageIntakeFacade::read(
        {.source = source, .depth = IntakeDepth::Full, .tables = game.tables()});
    REQUIRE(result.accepted.has_value());
    const std::optional<PackageId> id = PackageIdTextAdapter::fromText(package.id);
    CHECK(id == result.accepted->identity.id);
    CHECK(package.fileName() ==
          StoredNameAdapter::textOf(StoredNameAdapter::packageName(
              StoredAddonId::fromText("lantern").value(), result.accepted->identity.id)));

    const std::vector<SampleEntry> entries{SampleEntry(package)};
    const IndexReading reading =
        StoreIndexReadBuilder::build(StoreFolderBuilder::indexText(entries), kGame, 0);
    REQUIRE(reading.index.entries.size() == 1);
    const StoreEntry& entry = reading.index.entries.front();
    const PackageManifest& manifest = result.accepted->manifest;
    const game::AcceptedAddon facts = game.factsOf(*result.accepted, package.bytes.size());
    CHECK(entry.id == result.accepted->identity.id);
    CHECK(entry.fileBytes == package.bytes.size());
    CHECK(entry.intakeRevision == result.accepted->intakeRevision);
    CHECK(entry.labels.version == manifest.version);
    CHECK(entry.labels.api == manifest.api);
    CHECK(entry.labels.draft == manifest.draft);
    CHECK(entry.labels.title == facts.title);
    CHECK(entry.labels.kinds == facts.kinds);
    CHECK(entry.labels.preset ==
          std::vector<StoredPresetField>{{.name = "auto-aim", .value = true}});
    CHECK(entry.labels.packageClass == result.accepted->facts.packageClass);
    CHECK(entry.labels.saveEffect == result.accepted->facts.saveEffect);
}

TEST_CASE("two versions of one add-on are two packages", "[addons][store]") {
    const SamplePackage older = SamplePackage::of("lantern", 1);
    const SamplePackage newer = SamplePackage::of("lantern", 2);
    CHECK(older.id != newer.id);
    CHECK(older.fileName() != newer.fileName());
    CHECK(SamplePackage::of("lantern", 1).bytes == older.bytes);
}

TEST_CASE("a store for a test can lack its index or a folder, or hold any text",
          "[addons][store]") {
    const HostileFolderBuilder scratch("store-builder-holes");
    const SamplePackage walk = SamplePackage::of("walk");
    const std::filesystem::path bare = scratch.path() / "bare";
    StoreFolderBuilder(bare)
        .installed(walk)
        .withoutIndex()
        .withoutFolder("incoming")
        .withoutFolder("received")
        .build();
    CHECK(namesBelow(bare) ==
          std::vector<std::string>{"lock", "packages", "packages/" + walk.fileName()});

    const std::filesystem::path torn = scratch.path() / "torn";
    StoreFolderBuilder(torn).installed(walk).file("index.json", "{").build();
    CHECK(readTextFile(torn / "index.json") == "{");
}

TEST_CASE("a store for a test is made only in the scratch of its run and in an empty folder",
          "[addons][store]") {
    HostileFolderBuilder scratch("store-builder-place");
    constexpr const char* kElsewhere = "a store for a test lies in the scratch folder of its run";
    constexpr const char* kNotEmpty = "a store for a test begins in an empty folder";
    CHECK_THROWS_WITH(StoreFolderBuilder(test::scratchRoot()).build(), kElsewhere);
    const std::filesystem::path outside = test::scratchRoot() / ".." / "store-of-no-run";
    CHECK_THROWS_WITH(StoreFolderBuilder(outside).build(), kElsewhere);
    CHECK(FilePresenceAdapter::look(outside).presence == FilePresence::Absent);

    scratch.file("full/mine.txt", "mine");
    CHECK_THROWS_WITH(StoreFolderBuilder(scratch.path() / "full").build(), kNotEmpty);
    CHECK(namesBelow(scratch.path()) == std::vector<std::string>{"full", "full/mine.txt"});
}

TEST_CASE("a store for a test makes no file outside its own folder", "[addons][store]") {
    const HostileFolderBuilder scratch("store-builder-names");
    constexpr const char* kOutside = "each file of a store for a test lies in its folder";
    const std::filesystem::path root = scratch.path() / "store";
    const std::string absolute = paths::genericUtf8(scratch.path() / "beside.txt");
    for (const std::string& name :
         {std::string("../beside.txt"), std::string("packages/../../beside.txt"),
          std::string("../store-beside/a.txt"), std::string("."), std::string(), absolute}) {
        INFO(name);
        CHECK_THROWS_WITH(StoreFolderBuilder(root).file(name, "x").build(), kOutside);
    }
    CHECK_THROWS_WITH(
        StoreFolderBuilder(root).package("../elsewhere", SamplePackage::of("walk")).build(),
        kOutside);
    CHECK_THROWS_WITH(StoreFolderBuilder(root)
                          .package(paths::genericUtf8(scratch.path()), SamplePackage::of("walk"))
                          .build(),
                      kOutside);
    CHECK(namesBelow(scratch.path()).empty());

    StoreFolderBuilder(root).file("packages/../notes.txt", "mine").build();
    CHECK(readTextFile(root / "notes.txt") == "mine");
}
