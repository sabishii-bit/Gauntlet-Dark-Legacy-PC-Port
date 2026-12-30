#include <algorithm>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageOrderCommand.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::PlannedCallsBuilder;
using test::SamplePackage;
using test::StoreActEnd;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::opened::OpenedStoreFixture;

namespace {

using Ordering = Expected<OrderedPackage, PackageOrderRefusal>;
using Neighbour = std::optional<std::string_view>;

constexpr EntryWordRefusal kUnknown{.code = AddonCode::StoreUnknownPackage, .found = 0};
const std::vector<test::StepComplaint> kNoComplaints;

PackageId idOf(const SamplePackage& package) {
    return PackageIdTextAdapter::fromText(package.id).value();
}

Ordering order(OpenStore& store, std::string_view package, Neighbour neighbour = {}) {
    return PackageOrderCommand(store).execute({.package = package, .neighbour = neighbour});
}

std::unique_ptr<OpenStore> openedFrom(OpenedStoreFixture& store) {
    std::unique_ptr<OpenStore> opened = store.open().store;
    REQUIRE(opened != nullptr);
    return opened;
}

std::vector<StoreCallKind> callsSince(OpenedStoreFixture& store, usize before) {
    std::vector<StoreCallKind> kinds;
    std::ranges::transform(store.disk().calls() | std::views::drop(before),
                           std::back_inserter(kinds), &StoreCall::kind);
    return kinds;
}

void layFourAddons(StoreFolderBuilder& builder) {
    builder.entry(entryOf(cave()))
        .package("packages", cave())
        .received(lamp())
        .switchedOn(maze())
        .entry(entryOf(walk(), settle))
        .package("packages", walk());
}

void checkUnmoved(const Ordering& ordering, const SamplePackage& package) {
    REQUIRE(ordering.has_value());
    CHECK(*ordering == OrderedPackage{.id = idOf(package), .changed = false});
}

void checkRefusal(const Ordering& ordering, const EntryWordRefusal& reason, bool ofTheNeighbour) {
    REQUIRE_FALSE(ordering.has_value());
    CHECK(ordering.error() ==
          PackageOrderRefusal{.reason = reason, .isAboutTheNeighbour = ofTheNeighbour});
}

struct Move {
    const SamplePackage& (*package)();
    Neighbour neighbour;
    std::vector<usize> formerPlaces;
};

} // namespace

TEST_CASE("an add-on moves before another or to the end, and the others keep their order",
          "[addons][store]") {
    const Move move = GENERATE(values<Move>({{walk, "cave", {3, 0, 1, 2}},
                                             {walk, "maze", {0, 1, 3, 2}},
                                             {cave, "maze", {1, 0, 2, 3}},
                                             {cave, "walk", {1, 2, 0, 3}},
                                             {cave, {}, {1, 2, 3, 0}},
                                             {lamp, {}, {0, 2, 3, 1}}}));
    CAPTURE(move.package().addon, move.neighbour.value_or("the end"));
    OpenedStoreFixture store;
    layFourAddons(store.builder());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const StoreIndexMemento former = opened->index();
    const usize publishes = store.publishes();

    const Ordering ordering = order(*opened, move.package().addon, move.neighbour);
    REQUIRE(ordering.has_value());
    CHECK(*ordering == OrderedPackage{.id = idOf(move.package()), .changed = true});
    StoreIndexMemento expected = former;
    expected.entries.clear();
    for (const usize place : move.formerPlaces) {
        expected.entries.push_back(former.entries.at(place));
    }
    CHECK(opened->index() == expected);
    CHECK(store.list() == expected);
    CHECK(store.publishes() == publishes + 1);
}

TEST_CASE("a package id names the add-on and its neighbour as an add-on id does",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).installed(laterWalk()).received(lamp());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const Ordering ordering = order(*opened, laterWalk().id, walk().id);
    REQUIRE(ordering.has_value());
    CHECK(*ordering == OrderedPackage{.id = idOf(laterWalk()), .changed = true});
    CHECK(store.words() == Names{"walk.7 installed", "walk.0 installed on", "lamp.0 received"});
    REQUIRE(order(*opened, "lamp", laterWalk().id).has_value());
    CHECK(store.words() == Names{"lamp.0 received", "walk.7 installed", "walk.0 installed on"});
}

TEST_CASE("an add-on that is where it should be changes nothing and writes nothing",
          "[addons][store]") {
    const auto [package, neighbour] = GENERATE(values<std::pair<std::string_view, Neighbour>>(
        {{"cave", "cave"}, {"walk", "walk"}, {"cave", "lamp"}, {"maze", "walk"}, {"walk", {}}}));
    CAPTURE(package, neighbour.value_or("the end"));
    OpenedStoreFixture store;
    layFourAddons(store.builder());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const FolderSnapshot before = store.picture();
    const usize calls = store.disk().calls().size();
    const Ordering ordering = order(*opened, package, neighbour);
    REQUIRE(ordering.has_value());
    CHECK_FALSE(ordering->changed);
    CHECK(callsSince(store, calls).empty());
    CHECK(store.picture() == before);
}

TEST_CASE("the only add-on of a store has no other place", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().installed(walk());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    checkUnmoved(order(*opened, "walk"), walk());
    checkUnmoved(order(*opened, "walk", "walk"), walk());
}

TEST_CASE("the word at fault is told, the add-on's before its neighbour's", "[addons][store]") {
    constexpr EntryWordRefusal kAmbiguous{.code = AddonCode::StoreAmbiguousId, .found = 2};
    OpenedStoreFixture store;
    store.builder().installed(cave()).switchedOn(walk()).installed(laterWalk());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const FolderSnapshot before = store.picture();
    const usize calls = store.disk().calls().size();
    checkRefusal(order(*opened, "lamp", "cave"), kUnknown, false);
    checkRefusal(order(*opened, "walk", "cave"), kAmbiguous, false);
    checkRefusal(order(*opened, "cave", "lamp"), kUnknown, true);
    checkRefusal(order(*opened, "cave", "walk"), kAmbiguous, true);
    checkRefusal(order(*opened, "lamp", "walk"), kUnknown, false);
    checkRefusal(order(*opened, "cave", "end"), kUnknown, true);
    CHECK(callsSince(store, calls).empty());
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that is being removed keeps its place, and no word means it",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().installed(cave()).tombstone(maze()).installed(walk()).received(lamp());
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    REQUIRE(wordsOf(opened->index()).at(1) == "maze.0 installed removing");
    const usize calls = store.disk().calls().size();
    checkUnmoved(order(*opened, "cave", "walk"), cave());
    checkRefusal(order(*opened, "cave", "maze"), kUnknown, true);
    checkRefusal(order(*opened, "maze"), kUnknown, false);
    CHECK(callsSince(store, calls).empty());

    REQUIRE(order(*opened, "cave").has_value());
    CHECK(store.words() == Names{"walk.0 installed", "maze.0 installed removing", "lamp.0 received",
                                 "cave.0 installed"});
    REQUIRE(order(*opened, "lamp", "walk").has_value());
    CHECK(store.words() == Names{"lamp.0 received", "maze.0 installed removing", "walk.0 installed",
                                 "cave.0 installed"});
}

TEST_CASE("the add-ons are used in the new order, also after the next opening", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(cave()).installed(lamp()).switchedOn(maze()).switchedOn(walk());
    REQUIRE(order(*openedFrom(store), "walk", "cave").has_value());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const std::vector<StoreEntry>& entries = opened->index().entries;
    std::vector<PackageId> used;
    for (const PlannedMount& mount : MountPlanBuilder::build(entries, {}).mounts) {
        used.push_back(entries.at(mount.place).id);
    }
    CHECK(used == std::vector{idOf(walk()), idOf(cave()), idOf(maze())});
}

TEST_CASE("an order that cannot be written is told and leaves the former one", "[addons][store]") {
    OpenedStoreFixture store;
    layFourAddons(store.builder());
    const std::unique_ptr<OpenStore> opened = openedFrom(store);
    const StoreIndexMemento former = opened->index();
    const FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::Create}, kFull);
    const Ordering refused = order(*opened, "walk", "cave");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() ==
          PackageOrderRefusal{
              .reason = PublishRefusal{.step = PublishStep::CreatePending, .refusal = kFull}});
    CHECK(opened->index() == former);
    CHECK(store.picture() == before);
    REQUIRE(order(*opened, "walk", "cave").has_value());
    CHECK(store.words().front() == "walk.0 installed on");
}

TEST_CASE("an ordering that stops or is refused at any step leaves the former order or the new one",
          "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.opensASettledStore().publishes();
    const auto lay = [](const std::filesystem::path& root) {
        StoreFolderBuilder builder(root);
        layFourAddons(builder);
        builder.file("notes.txt", "mine").build();
    };
    const auto act = [](OpenStore& store) -> StoreActEnd {
        const Ordering ordering = order(store, "walk", "cave");
        const auto* const refusal =
            ordering ? nullptr : std::get_if<PublishRefusal>(&ordering.error().reason);
        return {.succeeds = ordering.has_value(),
                .code = refusal == nullptr
                            ? ""
                            : std::string(AddonCodeFlyweight::row(refusal->code).spelling)};
    };
    const test::StepReport report =
        test::StoreStepIterator::iterate(test::opened::planOfOnePublish(lay, act, calls.all()));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}
