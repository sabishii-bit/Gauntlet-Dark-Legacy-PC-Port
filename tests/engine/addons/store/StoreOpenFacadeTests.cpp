#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::opened::OpenedStoreFixture;

namespace {

constexpr std::string_view kPart = "incoming/00112233445566ff.part";
constexpr std::string_view kPending = "index.json.new";
constexpr std::string_view kPendingEarlier = "index.json.previous.new";

SampleEntry removedOf(const SamplePackage& package, std::string_view state = "installed") {
    return entryOf(package, [&](SampleEntry& entry) {
        entry.state = state;
        entry.removing = true;
    });
}

void leaveWork(OpenedStoreFixture& store) {
    store.builder()
        .switchedOn(walk())
        .tombstone(maze())
        .package("packages", lamp())
        .file(kPart, "half")
        .file(kPending, kHalfAList)
        .file(kPendingEarlier, kHalfAList);
}

void checkUnavailable(OpenedStoreFixture& store, const StoreOpening& opening,
                      std::optional<AddonCode> code) {
    CHECK(opening.mode == StoreMode::Unavailable);
    CHECK(opening.code == code);
    CHECK(opening.store == nullptr);
    CHECK_FALSE(opening.note.has_value());
    CHECK(store.isLockFree());
}

const OpenStore& writerOf(const StoreOpening& opening) {
    REQUIRE(opening.mode == StoreMode::Writer);
    REQUIRE(opening.store != nullptr);
    return *opening.store;
}

} // namespace

TEST_CASE("a store that is not there opens as empty, and nothing is made", "[addons][store]") {
    const bool isNamed = GENERATE(false, true);
    OpenedStoreFixture store;
    store.scratch().file("home/gauntlet", "game");
    const std::filesystem::path base = store.scratch().path();
    const FolderSnapshot before = FolderSnapshotBuilder::build(base);
    const StoreOpening opening =
        StoreOpenFacade(store.means(), base / "home")
            .open({.named = isNamed ? std::optional(base / "nowhere") : std::nullopt});
    CHECK(opening.mode == StoreMode::Empty);
    CHECK_FALSE(opening.code.has_value());
    CHECK_FALSE(opening.note.has_value());
    CHECK(opening.store == nullptr);
    CHECK(FolderSnapshotBuilder::build(base) == before);
    CHECK(std::ranges::all_of(store.disk().calls(), [](const StoreCall& call) {
        return call.kind == StoreCallKind::Look || call.kind == StoreCallKind::List;
    }));
}

TEST_CASE("a sound store opens as a writer that holds the lock and the list", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).received(lamp()).build();
    const std::string list = store.text(kIndex);
    {
        const StoreOpening opening = store.open();
        const OpenStore& writer = writerOf(opening);
        CHECK_FALSE(opening.code.has_value());
        CHECK_FALSE(opening.note.has_value());
        CHECK(wordsOf(writer.index()) == Names{"walk.0 installed on", "lamp.0 received"});
        CHECK(std::filesystem::equivalent(writer.folder().root(), store.root()));
        CHECK(writer.lock().isStillAtItsName());
        CHECK_FALSE(store.isLockFree());
    }
    CHECK(store.isLockFree());
    CHECK(store.text(kIndex) == list);
    CHECK(store.text(kEarlier) == list);
    CHECK(store.publishes() == 0);
    CHECK(store.opensUnchanged());
}

TEST_CASE("the store of an installation opens without being named", "[addons][store]") {
    OpenedStoreFixture store;
    const std::filesystem::path home = store.scratch().path() / "home";
    StoreFolderBuilder(home / "addons").switchedOn(walk()).build();
    const StoreOpening opening = StoreOpenFacade(store.means(), home).open();
    CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
}

TEST_CASE("an empty folder that is opened gets the lock and nothing else", "[addons][store]") {
    OpenedStoreFixture store;
    store.scratch().folder("store");
    const StoreOpening opening = store.open();
    CHECK(writerOf(opening).index() == StoreIndexMemento{});
    const FolderSnapshot now = store.picture();
    REQUIRE(now.entries.size() == 1);
    CHECK(now.entries.front().name == "lock");
}

TEST_CASE("a root that is refused is not opened", "[addons][store]") {
    OpenedStoreFixture store;
    const std::filesystem::path base = store.scratch().path();
    store.scratch().file("home/gauntlet", "game").file("other/notes.txt", "mine");
    const FolderSnapshot before = FolderSnapshotBuilder::build(base);
    std::filesystem::path named = base / "other";
    AddonCode expected = AddonCode::StoreNotAStore;
    SECTION("the folder holds other things") {}
    SECTION("the folder is the installation") {
        named = base / "home";
        expected = AddonCode::StoreRootRefused;
    }
    SECTION("the root is a file") {
        named = base / "other/notes.txt";
        expected = AddonCode::StoreUnwritable;
    }
    const StoreOpening opening =
        StoreOpenFacade(store.means(), base / "home").open({.named = named});
    CHECK(opening.mode == StoreMode::Unavailable);
    CHECK(opening.code == expected);
    CHECK(opening.store == nullptr);
    CHECK(FolderSnapshotBuilder::build(base) == before);
}

TEST_CASE("a store whose lock cannot be had is left alone", "[addons][store]") {
    OpenedStoreFixture store;
    leaveWork(store);
    store.builder().build();
    const FolderSnapshot before = store.picture();
    AddonCode expected = AddonCode::StoreBusy;
    std::optional<SystemRefusal> refusal;
    SECTION("another program holds it") {
        store.disk().answerLock(FileLockOutcome::Held, std::nullopt, StoreLimits::kLockTries);
    }
    SECTION("the disk has no locks") {
        store.disk().answerLock(FileLockOutcome::CannotLock, kFull);
        expected = AddonCode::StoreNoLock;
        refusal = kFull;
    }
    SECTION("the lock file cannot be opened") {
        store.disk().answerLock(FileLockOutcome::CannotOpen, kDenied, StoreLimits::kLockTries);
        expected = AddonCode::StoreUnwritable;
        refusal = kDenied;
    }
    SECTION("a link has its name") {
        store.disk().answerLock(FileLockOutcome::Link);
        expected = AddonCode::StoreLink;
    }
    const StoreOpening opening = store.open();
    checkUnavailable(store, opening, expected);
    CHECK(opening.refusal == refusal);
    CHECK(store.picture() == before);
}

TEST_CASE("a link that takes the place of a folder while the lock is taken is seen",
          "[addons][store]") {
    const std::string folder = GENERATE("packages", "received", "incoming");
    OpenedStoreFixture store;
    const std::string removed = maze().fileName();
    store.builder().entry(removedOf(maze())).withoutFolder(folder);
    store.scratch()
        .file("elsewhere/" + removed, "mine")
        .file("elsewhere/00112233445566ff.part", "mine");
    const std::filesystem::path elsewhere = store.scratch().path() / "elsewhere";
    const FolderSnapshot before = FolderSnapshotBuilder::build(elsewhere);
    bool isLinked = false;
    store.disk().refuseWhile({.kind = StoreCallKind::TakeLock}, kFull, [&] {
        isLinked = store.scratch().linkedFolder("store/" + folder, elsewhere);
        return false;
    });
    const StoreOpening opening = store.open();
    REQUIRE(isLinked);
    checkUnavailable(store, opening, AddonCode::StoreLink);
    CHECK(FolderSnapshotBuilder::build(elsewhere) == before);
    CHECK(store.words() == Names{"maze.0 installed removing"});
}

TEST_CASE("nothing is changed under a lock that is another one", "[addons][store]") {
    OpenedStoreFixture store;
    leaveWork(store);
    store.builder().build();
    const FolderSnapshot before = store.picture();
    store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
    checkUnavailable(store, store.open(), AddonCode::StoreLockMoved);
    CHECK(store.picture() == before);
}

TEST_CASE("a list that is out of reach leaves the store as it is", "[addons][store]") {
    OpenedStoreFixture store;
    leaveWork(store);
    AddonCode expected = AddonCode::StoreIndexUnreadable;
    std::optional<SystemRefusal> refusal;
    std::optional<VersionNumbers> neededGame;
    SECTION("it is of a newer game") {
        std::string newer = textOf({entryOf(walk())});
        newer.replace(newer.find("    1,\n    1,\n    3"), 19, "    9,\n    0,\n    0");
        store.builder().file(kIndex, newer);
        expected = AddonCode::StoreNewer;
        neededGame = VersionNumbers{9, 0, 0};
    }
    SECTION("it cannot be read") {
        store.disk().refuse({.kind = StoreCallKind::Read}, kDenied, kTriesToTheEnd);
        refusal = kDenied;
    }
    SECTION("it is not on this computer") {
        store.disk().answerLook("index.json", lookWith(FilePresence::NotLocal));
        expected = AddonCode::StoreIndexNotLocal;
    }
    store.builder().build();
    const FolderSnapshot before = store.picture();
    const StoreOpening opening = store.open();
    checkUnavailable(store, opening, expected);
    CHECK(opening.refusal == refusal);
    CHECK(opening.neededGame == neededGame);
    CHECK(store.picture() == before);
}

TEST_CASE("a written list that has not got its name yet is taken up", "[addons][store]") {
    OpenedStoreFixture store;
    const std::string list = textOf({entryOf(walk(), switchOn)});
    store.builder().withoutIndex().file(kPending, list).package("packages", walk()).build();
    SECTION("it gets its name") {
        const StoreOpening opening = store.open();
        CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
        CHECK(store.text(kIndex) == list);
        CHECK_FALSE(store.has(kPending));
    }
    SECTION("the name is refused to the end") {
        const FolderSnapshot before = store.picture();
        store.disk().refuse({.kind = StoreCallKind::MoveToFreeName}, kDenied, kTriesToTheEnd);
        const StoreOpening opening = store.open();
        checkUnavailable(store, opening, AddonCode::StoreUnwritable);
        CHECK(opening.refusal == kDenied);
        CHECK(store.picture() == before);
    }
}

TEST_CASE("an opening clears away what a stop left behind and no other name", "[addons][store]") {
    OpenedStoreFixture store;
    const std::vector<std::string_view> leftovers{kPart, kPending, kPendingEarlier};
    const std::vector<std::string_view> foreign{
        "incoming/notes.txt",      "incoming/00112233445566AA.part",
        "packages/notes.txt",      "index.json.new.old/its.txt",
        "index.json.previous.old", "later/00112233445566ff.part"};
    store.builder().switchedOn(walk());
    for (const std::string_view name : leftovers) {
        store.builder().file(name, kHalfAList);
    }
    for (const std::string_view name : foreign) {
        store.builder().file(name, "mine");
    }
    writerOf(store.open());
    for (const std::string_view name : leftovers) {
        CHECK_FALSE(store.has(name));
    }
    for (const std::string_view name : foreign) {
        CHECK(store.text(name) == "mine");
    }
    CHECK(store.publishes() == 0);
}

TEST_CASE("a folder under a name of the store is not cleared away", "[addons][store]") {
    OpenedStoreFixture store;
    const std::string_view name = GENERATE(kPart, kPending, kPendingEarlier);
    const std::string inner = std::format("{}/mine.txt", name);
    store.builder().switchedOn(walk()).file(inner, "mine");
    writerOf(store.open());
    CHECK(store.text(inner) == "mine");
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a leftover that cannot be deleted stops nothing and goes the next time",
          "[addons][store]") {
    const std::string_view name = GENERATE(kPart, kPending, kPendingEarlier);
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).file(name, "half");
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    const std::vector<std::string> warnings = test::warningsWhile([&] {
        const StoreOpening opening = store.open();
        writerOf(opening);
        CHECK_FALSE(opening.code.has_value());
    });
    CHECK(store.has(name) == (name != kPendingEarlier));
    REQUIRE_FALSE(warnings.empty());
    CHECK(warnings.front().contains("store.leftover"));
    writerOf(store.open());
    CHECK_FALSE(store.has(name));
}

TEST_CASE("the file of a removed add-on goes, and then its entry", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk());
    SECTION("it lies among the packages") {
        store.builder().tombstone(maze());
    }
    SECTION("it was received") {
        store.builder().entry(removedOf(maze(), "received")).package("received", maze());
    }
    SECTION("it lies in both folders") {
        store.builder().tombstone(maze()).package("received", maze());
    }
    SECTION("it lies in the other folder") {
        store.builder().entry(removedOf(maze())).package("received", maze());
    }
    SECTION("it is gone already") {
        store.builder().entry(removedOf(maze()));
    }
    SECTION("the other folder is gone") {
        store.builder().tombstone(maze()).withoutFolder("received");
    }
    const StoreOpening opening = store.open();
    CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
    CHECK_FALSE(opening.note.has_value());
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK_FALSE(store.has(in("received", maze())));
    CHECK(store.has(in("packages", walk())));
    CHECK(store.publishes() == 1);
}

TEST_CASE("a removed add-on stays in the list while its file may still be there",
          "[addons][store]") {
    OpenedStoreFixture store;
    bool isFileThere = true;
    SECTION("the deletion is refused to the end") {
        store.builder().tombstone(maze());
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    SECTION("the file cannot be looked at") {
        store.builder().tombstone(maze());
        store.disk().answerLook(in("packages", maze()), lookWith(FilePresence::Unreadable));
    }
    SECTION("its folder cannot be listed") {
        store.builder().tombstone(maze());
        store.disk().refuse({.kind = StoreCallKind::List, .name = "packages"}, kDenied, 2);
    }
    SECTION("the other folder cannot be listed") {
        store.builder().tombstone(maze());
        store.disk().refuse({.kind = StoreCallKind::List, .name = "received"}, kDenied, 2);
        isFileThere = false;
    }
    SECTION("its folder is not there") {
        store.builder().entry(removedOf(maze())).withoutFolder("packages");
        isFileThere = false;
    }
    SECTION("the lock is another one by then") {
        store.builder().tombstone(maze());
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock, .nth = 2}, kFull,
                                 [] { return true; });
    }
    const StoreOpening opening = store.open();
    CHECK(wordsOf(writerOf(opening).index()) == Names{"maze.0 installed removing"});
    CHECK_FALSE(opening.code.has_value());
    CHECK(store.has(in("packages", maze())) == isFileThere);
    CHECK(store.publishes() == 0);
}

TEST_CASE("what is not a file in the place of a removed add-on is left alone", "[addons][store]") {
    OpenedStoreFixture store;
    const std::string place = in("packages", maze());
    store.builder().entry(removedOf(maze()));
    store.scratch().file("elsewhere/mine.txt", "mine");
    SECTION("a folder") {
        store.builder().file(place + "/mine.txt", "mine");
    }
    SECTION("a link") {
        store.builder().build();
        REQUIRE(
            store.scratch().linkedFolder("store/" + place, store.scratch().path() / "elsewhere"));
    }
    writerOf(store.open());
    CHECK(store.text(place + "/mine.txt") == "mine");
    CHECK(store.words().empty());
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a file that a live entry names is not deleted for a removed one", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder()
        .entry(entryOf(walk(),
                       [](SampleEntry& entry) {
                           entry.removing = true;
                           entry.id.back() = entry.id.back() == '0' ? '1' : '0';
                       }))
        .switchedOn(walk());
    const StoreOpening opening = store.open();
    CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
    CHECK(store.has(in("packages", walk())));
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a refused flush after a deletion is only told", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().tombstone(maze());
    store.disk().refuse({.kind = StoreCallKind::FlushFolder, .name = "packages"}, kFull);
    const std::vector<std::string> warnings = test::warningsWhile([&] { writerOf(store.open()); });
    CHECK(warnings.size() == 1);
    CHECK(store.words().empty());
}

TEST_CASE("a store whose sweep cannot be written is open all the same", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).tombstone(maze()).build();
    const std::string list = store.text(kIndex);
    store.disk().refuse({.kind = StoreCallKind::Create}, kFull);
    {
        const StoreOpening opening = store.open();
        CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
        CHECK(opening.code == AddonCode::StoreUnwritable);
        CHECK(opening.refusal == kFull);
        CHECK_FALSE(store.isLockFree());
    }
    CHECK(store.text(kIndex) == list);
    CHECK_FALSE(store.has(kEarlier));
    const StoreOpening again = store.open();
    writerOf(again);
    CHECK_FALSE(again.code.has_value());
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a list that had to be built anew and is not on the disk opens nothing",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().package("packages", walk());
    const bool isLost = GENERATE(false, true);
    if (isLost) {
        store.builder().withoutIndex();
    } else {
        store.builder().file(kIndex, kHalfAList);
    }
    SECTION("the write is refused") {
        const usize publishing = isLost ? 1 : 2;
        store.disk().refuse({.kind = StoreCallKind::Create, .nth = publishing}, kFull);
        const StoreOpening opening = store.open();
        checkUnavailable(store, opening, AddonCode::StoreUnwritable);
        CHECK(opening.refusal == kFull);
    }
    SECTION("a file cannot be judged") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = in("packages", walk())}, kDenied,
                            kTriesToTheEnd);
        checkUnavailable(store, store.open(), AddonCode::StoreIncomplete);
    }
    CHECK(store.has(in("packages", walk())));
    CHECK(store.open().note == noteOf(AddonCode::StoreRebuilt, {0, 1, 0}));
    CHECK(store.words() == Names{"walk.0 received adopted"});
}

TEST_CASE("an opening that repaired or built the list says so and leaves the earlier list alone",
          "[addons][store]") {
    OpenedStoreFixture store;
    const std::string earlier = textOf({entryOf(walk(), settle)});
    store.builder().earlierEntry(entryOf(walk(), settle)).package("packages", walk());
    std::optional<Finding> expected;
    SECTION("an entry was broken") {
        store.builder().entry(entryOf(walk())).entry(entryOf(maze(), breakIt));
        expected = noteOf(AddonCode::StoreRepaired, {1});
    }
    SECTION("the list was damaged") {
        store.builder().file(kIndex, kHalfAList);
        expected = noteOf(AddonCode::StoreRebuilt, {1, 0, 0});
    }
    SECTION("the earlier list knew a file that had no entry") {
        store.builder().installed(cave());
    }
    SECTION("neither list knew a file") {
        store.builder().entry(entryOf(walk())).package("packages", cave());
    }
    const StoreOpening opening = store.open();
    writerOf(opening);
    CHECK(opening.note == expected);
    CHECK_FALSE(opening.code.has_value());
    CHECK(store.text(kEarlier) == earlier);
}

TEST_CASE("the earlier list is not replaced while it could not be read", "[addons][store]") {
    OpenedStoreFixture store;
    const std::string earlier = textOf({entryOf(walk(), settle)});
    store.builder().installed(cave()).file(kEarlier, earlier).package("packages", walk());
    store.disk().refuse({.kind = StoreCallKind::Read, .name = kEarlier}, kDenied, kTriesToTheEnd);
    writerOf(store.open());
    CHECK(store.text(kEarlier) == earlier);
}

TEST_CASE("a file that was put in by hand is received, and other names stay", "[addons][store]") {
    OpenedStoreFixture store;
    const SamplePackage other = withOtherBytes(cave());
    store.builder()
        .switchedOn(walk())
        .package("packages", maze())
        .package("packages", other)
        .file("packages/Maze.gwad", "mine");
    const StoreOpening opening = store.open();
    CHECK(wordsOf(writerOf(opening).index()) ==
          Names{"walk.0 installed on", "maze.0 received adopted"});
    CHECK(store.has(in("received", maze())));
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(store.has(in("packages", other)));
    CHECK(store.text("packages/Maze.gwad") == "mine");
}

TEST_CASE("the log names an entry whose file is gone", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).entry(entryOf(maze()));
    const std::vector<std::string> warnings = test::warningsWhile([&] { writerOf(store.open()); });
    CHECK(warnings ==
          std::vector{std::format("The file {} is gone, and its entry leaves the list of add-ons.",
                                  maze().fileName())});
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a folder that is absent marks its entries, and one that cannot be read does not",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().entry(entryOf(walk(), settle));
    Names expected{"walk.0 installed on"};
    SECTION("it is absent") {
        store.builder().withoutFolder("packages");
        expected = {"walk.0 installed on package.missing"};
    }
    SECTION("it cannot be read") {
        store.builder().package("packages", walk());
        store.disk().refuse({.kind = StoreCallKind::List, .name = "packages"}, kDenied);
    }
    const StoreOpening opening = store.open();
    CHECK(wordsOf(writerOf(opening).index()) == expected);
    CHECK_FALSE(opening.code.has_value());
    CHECK(store.words() == expected);
    CHECK(store.list().entries.front().settings.size() == 1);
}

TEST_CASE("a game waits for the holder of the lock and says so once", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk());
    std::vector<StoreMode> modes;
    const auto observe = [&](StoreMode mode) { modes.push_back(mode); };
    SECTION("the holder lets go") {
        store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 30);
        const StoreOpening opening =
            store.open({.patience = LockPatience::WaitsForHolder, .modeObserver = observe});
        CHECK(wordsOf(writerOf(opening).index()) == Names{"walk.0 installed on"});
    }
    SECTION("the holder never lets go") {
        store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 1'000);
        checkUnavailable(
            store, store.open({.patience = LockPatience::WaitsForHolder, .modeObserver = observe}),
            AddonCode::StoreBusy);
        CHECK(store.clock().elapsed() == StoreLimits::kLongestLockWait);
    }
    SECTION("nobody asks") {
        store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 30);
        writerOf(store.open({.patience = LockPatience::WaitsForHolder}));
        modes.push_back(StoreMode::Waiting);
    }
    CHECK(modes == std::vector{StoreMode::Waiting});
}

TEST_CASE("a verb does not wait for the holder of the lock", "[addons][store]") {
    OpenedStoreFixture store;
    std::vector<StoreMode> modes;
    store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 1'000);
    checkUnavailable(store,
                     store.open({.modeObserver = [&](StoreMode mode) { modes.push_back(mode); }}),
                     AddonCode::StoreBusy);
    CHECK(modes.empty());
    CHECK(store.clock().pauses().size() == StoreLimits::kLockTries - 1);
}

TEST_CASE("an opening that is asked to stop changes nothing", "[addons][store]") {
    OpenedStoreFixture store;
    leaveWork(store);
    store.builder().build();
    const FolderSnapshot before = store.picture();
    store.stop().request_stop();
    checkUnavailable(store, store.open({}, store.stop().get_token()), std::nullopt);
    CHECK(store.picture() == before);
}
