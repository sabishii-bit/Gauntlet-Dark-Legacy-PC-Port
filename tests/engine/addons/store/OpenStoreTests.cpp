#include <algorithm>
#include <filesystem>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Types.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::SampleEntry;
using test::StoreCall;
using test::StoreCallKind;
using test::opened::OpenedStoreFixture;

namespace {

PublishRefusal refusedAt(PublishStep step, AddonCode code = AddonCode::StoreUnwritable) {
    return {.code = code, .step = step};
}

PublishRefusal unwritableAt(PublishStep step, SystemRefusal refusal) {
    return {.step = step, .refusal = refusal};
}

std::vector<StoreCallKind> callsSince(OpenedStoreFixture& store, usize before) {
    std::vector<StoreCallKind> kinds;
    std::ranges::transform(store.disk().calls() | std::views::drop(before),
                           std::back_inserter(kinds), &StoreCall::kind);
    return kinds;
}

} // namespace

TEST_CASE("a store whose folder of packages was taken away keeps every entry when the folder is "
          "made again",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder()
        .entry(entryOf(walk(), settle))
        .entry(entryOf(cave(), [](SampleEntry& entry) { entry.lastRun = "ok"; }))
        .received(lamp())
        .withoutFolder("packages");
    StoreIndexMemento expected =
        readingOf(textOf({entryOf(walk(), settle),
                          entryOf(cave(), [](SampleEntry& entry) { entry.lastRun = "ok"; }),
                          entryOf(lamp(), receive)}))
            .index;
    expected.entries.at(0).problem = "package.missing";
    expected.entries.at(1).problem = "package.missing";
    {
        const StoreOpening opening = store.open();
        REQUIRE(opening.store != nullptr);
        CHECK_FALSE(store.has("packages"));
        CHECK(store.list() == expected);
        CHECK(opening.store->makeFolders() == std::nullopt);
        CHECK(store.has("packages"));
    }
    CHECK(store.open().mode == StoreMode::Writer);
    CHECK(store.list() == expected);
    CHECK(store.opensUnchanged());
}

TEST_CASE("the folders are made once and the root is flushed for them", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().withoutIndex().withoutFolder("packages").withoutFolder("incoming");
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    CHECK_FALSE(store.has("packages"));
    CHECK_FALSE(store.has("incoming"));

    usize before = store.disk().calls().size();
    CHECK(opening.store->makeFolders() == std::nullopt);
    CHECK(callsSince(store, before) == std::vector{StoreCallKind::CompareLock, StoreCallKind::Look,
                                                   StoreCallKind::MakeFolder, StoreCallKind::Look,
                                                   StoreCallKind::Look, StoreCallKind::MakeFolder,
                                                   StoreCallKind::FlushFolder});
    CHECK(store.has("packages"));
    CHECK(store.has("incoming"));

    before = store.disk().calls().size();
    CHECK(opening.store->makeFolders() == std::nullopt);
    CHECK(callsSince(store, before) == std::vector{StoreCallKind::CompareLock, StoreCallKind::Look,
                                                   StoreCallKind::Look, StoreCallKind::Look});
}

TEST_CASE("a folder that cannot be made is told", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().withoutFolder("incoming");
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    PublishRefusal expected;
    SECTION("the system refuses") {
        store.disk().refuse({.kind = StoreCallKind::MakeFolder}, kFull);
        expected = unwritableAt(PublishStep::MakeFolder, kFull);
    }
    SECTION("the name cannot be looked at") {
        store.disk().refuse({.kind = StoreCallKind::Look, .name = "incoming"}, kDenied);
        expected = unwritableAt(PublishStep::MakeFolder, kDenied);
    }
    SECTION("a file has the name") {
        store.scratch().file("store/incoming", "mine");
        expected = refusedAt(PublishStep::MakeFolder);
    }
    SECTION("a link has the name") {
        store.scratch().folder("elsewhere");
        REQUIRE(
            store.scratch().linkedFolder("store/incoming", store.scratch().path() / "elsewhere"));
        expected = refusedAt(PublishStep::MakeFolder, AddonCode::StoreLink);
    }
    SECTION("the lock is another one") {
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
        expected = refusedAt(PublishStep::CompareLock, AddonCode::StoreLockMoved);
    }
    const FolderSnapshot before = store.picture();
    CHECK(opening.store->makeFolders() == expected);
    CHECK(store.picture() == before);
}

TEST_CASE("folders whose flush is refused are there, and the log says so", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().withoutFolder("incoming");
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    store.disk().refuse({.kind = StoreCallKind::FlushFolder}, kFull);
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { CHECK(opening.store->makeFolders() == std::nullopt); });
    CHECK(warnings.size() == 1);
    CHECK(store.has("incoming"));
}

TEST_CASE("no folder is made while the marks of the opening are not on the disk",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().entry(entryOf(walk(), switchOn)).withoutFolder("packages").build();
    store.disk().refuse({.kind = StoreCallKind::Create}, kFull);
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    CHECK(opening.code == AddonCode::StoreUnwritable);
    CHECK(opening.store->unpublished() == unwritableAt(PublishStep::CreatePending, kFull));
    CHECK(opening.store->makeFolders() == unwritableAt(PublishStep::CreatePending, kFull));
    CHECK_FALSE(store.has("packages"));

    CHECK(opening.store->publish(opening.store->index()) == std::nullopt);
    CHECK_FALSE(opening.store->unpublished().has_value());
    CHECK(store.words() == Names{"walk.0 installed on package.missing"});
    CHECK(opening.store->makeFolders() == std::nullopt);
    CHECK(store.has("packages"));
}

TEST_CASE("a folder that is lost after the opening is not made again before its entries are marked",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder()
        .installed(cave())
        .entry(entryOf(walk(), settle))
        .package("packages", walk())
        .received(lamp());
    StoreIndexMemento expected =
        readingOf(textOf({entryOf(cave()), entryOf(walk(), settle), entryOf(lamp(), receive)}))
            .index;
    const std::string lost = GENERATE("packages", "received");
    const bool wasListed = GENERATE(true, false);
    if (!wasListed) {
        store.disk().refuse({.kind = StoreCallKind::List, .name = lost}, kDenied);
    }
    {
        const StoreOpening opening = store.open();
        REQUIRE(opening.store != nullptr);
        CHECK(opening.store->index() == expected);
        std::filesystem::remove_all(store.root() / lost);
        CHECK(opening.store->makeFolders() == refusedAt(PublishStep::MakeFolder));
        CHECK_FALSE(store.has(lost));
        CHECK(store.list() == expected);
    }
    for (StoreEntry& entry : expected.entries) {
        if ((entry.state == StoredState::Received) == (lost == "received")) {
            entry.problem = "package.missing";
        }
    }
    {
        const StoreOpening opening = store.open();
        REQUIRE(opening.store != nullptr);
        CHECK(store.list() == expected);
        CHECK(opening.store->makeFolders() == std::nullopt);
        CHECK(store.has(lost));
    }
    CHECK(store.open().mode == StoreMode::Writer);
    CHECK(store.list() == expected);
}

TEST_CASE("a removed add-on does not keep its lost folder from being made", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().entry(entryOf(maze(), markRemoved)).withoutFolder("packages");
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    CHECK(wordsOf(opening.store->index()) == Names{"maze.0 installed removing"});
    CHECK(opening.store->makeFolders() == std::nullopt);
    CHECK(store.has("packages"));
}

TEST_CASE("an open store takes a list over when it is on the disk", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk());
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    StoreIndexMemento wanted = opening.store->index();
    wanted.entries.front().enabled = false;

    store.disk().refuse({.kind = StoreCallKind::Create}, kFull);
    CHECK(opening.store->publish(wanted) == unwritableAt(PublishStep::CreatePending, kFull));
    CHECK(wordsOf(opening.store->index()) == Names{"walk.0 installed on"});
    CHECK(store.words() == Names{"walk.0 installed on"});

    CHECK(opening.store->publish(wanted) == std::nullopt);
    CHECK(opening.store->index() == wanted);
    CHECK(store.list() == wanted);
}
