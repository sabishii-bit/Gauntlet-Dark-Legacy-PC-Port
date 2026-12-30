#include <algorithm>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <ranges>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreRecoveryBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

TEST_CASE("a lost or damaged list is built anew from the earlier list and from the files",
          "[addons][store]") {
    const bool isDamaged = GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder()
        .earlierEntry(entryOf(walk(), settle))
        .earlierEntry(entryOf(lamp(), receive))
        .package("packages", walk())
        .package("received", lamp())
        .package("packages", cave())
        .package("received", maze());
    if (isDamaged) {
        store.builder().file(kIndex, kHalfAList).file(kDamaged, "older");
    } else {
        store.builder().withoutIndex();
    }

    const StoreRecovery recovery = store.recover();
    CHECK(recovery.note == noteOf(AddonCode::StoreRebuilt, {2, 2, 0}));
    CHECK(recovery.restored == 2);
    CHECK(recovery.adopted == 2);
    CHECK_FALSE(recovery.code.has_value());
    CHECK_FALSE(recovery.refusal.has_value());
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 received",
                                 "cave.0 received adopted", "maze.0 received adopted"});
    CHECK(recovery.index == store.list());
    const StoreIndexMemento earlier = readingOf(store.text(kEarlier)).index;
    CHECK(std::ranges::equal(earlier.entries, recovery.index.entries | std::views::take(2)));
    CHECK(store.publishes() == 1);
    CHECK(store.has(in("packages", walk())));
    CHECK(store.has(in("received", cave())));
    CHECK_FALSE(store.has(in("packages", cave())));
    CHECK(store.has(kDamaged) == isDamaged);
    CHECK((!isDamaged || store.text(kDamaged) == kHalfAList));
    CHECK(store.text("notes.txt") == "mine");
    CHECK(store.isSettled());
}

TEST_CASE("a broken entry comes back from the earlier list, and the rest of the list stays",
          "[addons][store]") {
    const bool hasALaterOne = GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder()
        .installed(lamp())
        .entry(entryOf(walk(), breakIt))
        .package("packages", walk())
        .earlierEntry(entryOf(walk(), settle));
    if (hasALaterOne) {
        store.builder().switchedOn(laterWalk());
    }
    const IndexLoading loaded = store.load();
    const std::string before = store.text(kIndex);

    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.note == noteOf(AddonCode::StoreRepaired, {1}));
    CHECK(recovery.restored == 1);
    CHECK(store.words() ==
          (hasALaterOne ? Names{"lamp.0 installed", "walk.7 installed on", "walk.0 installed"}
                        : Names{"lamp.0 installed", "walk.0 installed on"}));
    CHECK(store.list().entries.back().settings.size() == 1);
    CHECK(store.text(kDamaged) == before);
    CHECK(store.isSettled());
}

TEST_CASE("a broken entry does not come back beside an entry with its file name",
          "[addons][store]") {
    SamplePackage twin = walk();
    twin.id.back() = twin.id.back() == '0' ? '1' : '0';
    RecoveredStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .entry(entryOf(twin, breakIt))
        .earlierEntry(entryOf(twin, switchOn));
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.note == noteOf(AddonCode::StoreRepaired, {1}));
    CHECK(recovery.restored == 0);
    CHECK_FALSE(recovery.refusal.has_value());
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a broken entry that no earlier list knows costs only its own", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(lamp()).entry(entryOf(walk(), breakIt));
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.note == noteOf(AddonCode::StoreRepaired, {1}));
    CHECK(store.words() == Names{"lamp.0 installed on"});
    CHECK(store.isSettled());
}

TEST_CASE("a file that a sound list does not name gets its earlier entry back, switched off",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .earlierEntry(entryOf(walk(), settle))
        .earlierEntry(entryOf(maze(), switchOn))
        .earlierEntry(entryOf(cave(), switchOn))
        .package("packages", walk())
        .package("received", cave())
        .switchedOn(lamp());
    const StoreRecovery recovery = store.recover();
    CHECK_FALSE(recovery.note.has_value());
    CHECK(recovery.restored == 2);
    CHECK(recovery.adopted == 0);
    CHECK_FALSE(recovery.stillNeedsEarlierList);
    CHECK(store.words() == Names{"lamp.0 installed on", "walk.0 installed", "cave.0 received"});
    CHECK(store.list().entries.at(1).settings.size() == 1);
    CHECK(store.list().entries.at(1).addedDay == test::kSampleDay);
    CHECK(store.judge().depths.empty());
    for (const StoreCall& call : store.calls(StoreCallKind::Open)) {
        CHECK(call.name == kEarlier);
    }
    CHECK(store.isSettled());
}

TEST_CASE("a file without an entry is taken in as received and switched off", "[addons][store]") {
    const bool isInPackages = GENERATE(false, true);
    const bool hasReceivedFolder = !isInPackages || GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).package(isInPackages ? "packages" : "received", lamp());
    if (!hasReceivedFolder) {
        store.builder().withoutFolder("received");
    }
    const StoreRecovery recovery = store.recover();
    CHECK_FALSE(recovery.note.has_value());
    CHECK(recovery.adopted == 1);
    CHECK(recovery.restored == 0);
    const StoreIndexMemento expected =
        readingOf(textOf({entryOf(walk(), switchOn), entryOf(lamp(),
                                                             [](SampleEntry& entry) {
                                                                 entry.state = "received";
                                                                 entry.adopted = true;
                                                                 entry.added = kToday;
                                                                 entry.used = kToday;
                                                             })}))
            .index;
    CHECK(store.list() == expected);
    CHECK(recovery.index == expected);
    CHECK((store.judge().depths == std::vector{IntakeDepth::Definitions}));
    CHECK(readFile(store.root() / in("received", lamp())) == lamp().bytes);
    CHECK_FALSE(store.has(in("packages", lamp())));
    CHECK(store.has(in("packages", walk())));
    CHECK(store.isSettled());
}

TEST_CASE("each file that is taken in has its entry before the next one is looked at",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).package("packages", maze()).package("received", cave());
    SECTION("all of them") {
        CHECK(store.recover().adopted == 2);
        CHECK(store.publishes() == 2);
    }
    SECTION("a stop loses one at most") {
        store.disk().stopBefore({.kind = StoreCallKind::Open, .name = in("packages", maze())});
        CHECK(store.recover().adopted == 1);
        CHECK(store.words() == Names{"walk.0 installed on", "cave.0 received adopted"});
    }
    SECTION("the entry is on the disk before the file moves") {
        store.disk().stopBefore({.kind = StoreCallKind::MoveToFreeName});
        store.recover();
        CHECK(store.words() ==
              Names{"walk.0 installed on", "cave.0 received adopted", "maze.0 received adopted"});
        CHECK(store.has(in("packages", maze())));
    }
}

TEST_CASE("a file that is not what its name says, or that is refused, stays without an entry",
          "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    RecoveredStoreFixture store;
    usize refused = 1;
    SECTION("other digits") {
        SamplePackage misnamed = walk();
        misnamed.id = lamp().id;
        store.builder().package(GENERATE("packages", "received"), misnamed);
    }
    SECTION("another add-on's name") {
        SamplePackage misnamed = walk();
        misnamed.addon = "stroll";
        store.builder().package(GENERATE("packages", "received"), misnamed);
    }
    SECTION("no package at all") {
        SamplePackage broken = walk();
        broken.bytes.resize(GENERATE(0, 5, 60));
        store.builder().package("packages", broken);
    }
    SECTION("a folder under a package's name") {
        store.builder().file(in("packages", walk()) + "/inner.txt", "mine");
        refused = 0;
    }
    SECTION("any other name") {
        store.builder().file("packages/walk.gwad", "mine").file("received/a/b.gwad", "mine");
        refused = 0;
    }
    store.builder().package("packages", lamp());
    if (isRebuild) {
        store.builder().withoutIndex();
    }
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.adopted == 1);
    CHECK(recovery.refused == refused);
    CHECK((!isRebuild || recovery.note == noteOf(AddonCode::StoreRebuilt, {0, 1, refused})));
    CHECK(store.words() == Names{"lamp.0 received adopted"});
    CHECK(store.isSettled());
}

TEST_CASE("a file above the largest package is refused without a look at its bytes",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().package("received", walk());
    const IndexLoading loaded = store.load();
    std::filesystem::resize_file(store.root() / in("received", walk()),
                                 StoreLimits::kMostPackageBytes + 1);
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.refused == 1);
    CHECK(recovery.adopted == 0);
    CHECK(store.calls(StoreCallKind::Read).empty());
    CHECK(store.has(in("received", walk())));
}

TEST_CASE("a link under the name of a package is never opened and stays", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().withoutIndex();
    store.load();
    store.scratch().file("outside.gwad", "mine");
    if (!store.scratch().symbolicLink("store/" + in("packages", walk()),
                                      store.scratch().path() / "outside.gwad")) {
        SKIP("this user may not make symbolic links");
    }
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.note == noteOf(AddonCode::StoreRebuilt, {0, 0, 1}));
    CHECK(store.calls(StoreCallKind::Open).empty());
    CHECK(std::filesystem::is_symlink(store.root() / in("packages", walk())));
    CHECK(readTextFile(store.scratch().path() / "outside.gwad") == "mine");
}

TEST_CASE("a rebuild that cannot judge every file writes nothing", "[addons][store]") {
    RecoveredStoreFixture store;
    std::stop_source stop;
    store.builder()
        .file(kIndex, kHalfAList)
        .package("packages", walk())
        .package("received", lamp())
        .earlierEntry(entryOf(maze()));
    const IndexLoading loaded = store.load();
    REQUIRE(loaded.standing == IndexStanding::Damaged);
    SECTION("a folder that cannot be listed") {
        store.disk().refuse({.kind = StoreCallKind::List, .name = GENERATE("packages", "received")},
                            kDenied);
    }
    SECTION("a file that is not on this device") {
        store.disk().answerLook(in("packages", walk()), lookWith(FilePresence::NotLocal));
    }
    SECTION("a name that cannot be looked at") {
        store.disk().answerLook(in("received", lamp()), lookWith(FilePresence::Unreadable));
    }
    SECTION("a file that is held to the end") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = in("packages", walk())}, kDenied,
                            kTriesToTheEnd);
    }
    SECTION("bytes that are refused") {
        store.disk().refuse({.kind = StoreCallKind::Read, .name = in("packages", walk())}, kFull);
    }
    SECTION("bytes that are refused at the second reading") {
        store.disk().refuse({.kind = StoreCallKind::Read, .name = in("packages", walk()), .nth = 3},
                            kFull);
    }
    SECTION("an earlier list that cannot be read") {
        store.disk().refuse({.kind = StoreCallKind::Read, .name = kEarlier}, kFull);
    }
    SECTION("no memory") {
        store.judge().hasNoMemory = true;
    }
    SECTION("a wish to stop") {
        stop.request_stop();
    }
    const FolderSnapshot before = store.picture();
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index, stop.get_token());
    CHECK(recovery.code == AddonCode::StoreIncomplete);
    CHECK_FALSE(recovery.note.has_value());
    CHECK_FALSE(recovery.refusal.has_value());
    CHECK(recovery.index == StoreIndexMemento{});
    CHECK(store.picture() == before);
}

TEST_CASE("a file for whose hash there is no memory is not judged", "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder().package("packages", walk());
    if (isRebuild) {
        store.builder().file(kIndex, kHalfAList);
    }
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    store.disk().refuseWhile({.kind = StoreCallKind::Open}, kDenied,
                             []() -> bool { throw std::bad_alloc(); });
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.code == (isRebuild ? std::optional(AddonCode::StoreIncomplete) : std::nullopt));
    CHECK(recovery.adopted == 0);
    CHECK(recovery.refused == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("a rebuild without any file to judge ends with a wish to stop too", "[addons][store]") {
    RecoveredStoreFixture store;
    std::stop_source stop;
    stop.request_stop();
    store.builder().file(kIndex, kHalfAList);
    CHECK(store.recover(stop.get_token()).code == AddonCode::StoreIncomplete);
    CHECK(store.text(kIndex) == kHalfAList);
}

TEST_CASE("under a list that was read, a file that cannot be judged now waits for the next time",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(maze()).package("packages", lamp()).package("packages", walk());
    const IndexLoading loaded = store.load();
    SECTION("not on this device") {
        store.disk().answerLook(in("packages", lamp()), lookWith(FilePresence::NotLocal));
    }
    SECTION("held to the end") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = in("packages", lamp())}, kDenied,
                            kTriesToTheEnd);
    }
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.adopted == 1);
    CHECK(recovery.refused == 0);
    CHECK_FALSE(recovery.code.has_value());
    CHECK(store.words() == Names{"maze.0 installed on", "walk.0 received adopted"});
    CHECK(store.has(in("packages", lamp())));
}

TEST_CASE("a wish to stop takes in no further file and keeps the list", "[addons][store]") {
    RecoveredStoreFixture store;
    std::stop_source stop;
    stop.request_stop();
    store.builder().switchedOn(maze()).package("received", lamp());
    const StoreRecovery recovery = store.recover(stop.get_token());
    CHECK(recovery.adopted == 0);
    CHECK_FALSE(recovery.code.has_value());
    CHECK(wordsOf(recovery.index) == Names{"maze.0 installed on"});
    CHECK(store.calls(StoreCallKind::Open).empty());
}

TEST_CASE("no file is taken in while an earlier list is there that cannot be read",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .switchedOn(maze())
        .package("packages", walk())
        .earlierEntry(entryOf(walk(), settle));
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::Read, .name = kEarlier}, kFull);
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.stillNeedsEarlierList);
    CHECK(recovery.adopted == 0);
    CHECK_FALSE(recovery.code.has_value());
    CHECK(store.picture() == before);
    CHECK(store.recover().restored == 1);
    CHECK(store.words() == Names{"maze.0 installed on", "walk.0 installed"});
}

TEST_CASE(
    "an entry whose folder is lost comes back as missing, and one whose file is gone does not",
    "[addons][store]") {
    const std::string lost = GENERATE("packages", "received", "");
    RecoveredStoreFixture store;
    store.builder()
        .withoutIndex()
        .withoutFolder(lost)
        .package(lost == "packages" ? "received" : "packages", maze())
        .earlierEntry(entryOf(walk(), settle))
        .earlierEntry(entryOf(lamp(), receive));
    const StoreRecovery recovery = store.recover();
    Names expected{"maze.0 received adopted"};
    if (!lost.empty()) {
        expected.insert(expected.begin(), lost == "packages" ? "walk.0 installed on package.missing"
                                                             : "lamp.0 received package.missing");
    }
    CHECK(store.words() == expected);
    CHECK(recovery.restored == (lost.empty() ? 0 : 1));
    CHECK(store.has("packages") == (lost != "packages"));
    CHECK(store.has(in("received", maze())));
    CHECK(store.isSettled());
}

TEST_CASE("under a list that was read only a broken entry comes back without its file",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .received(maze())
        .entry(entryOf(walk(), breakIt))
        .withoutFolder("packages")
        .earlierEntry(entryOf(walk(), switchOn))
        .earlierEntry(entryOf(lamp(), switchOn));
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.restored == 1);
    CHECK(store.words() == Names{"maze.0 received", "walk.0 installed on package.missing"});
    CHECK(recovery.dropped.empty());
    CHECK(store.isSettled());
}

TEST_CASE("what the earlier list calls removed comes back only as a file that was found",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .withoutIndex()
        .package("packages", walk())
        .earlierEntry(entryOf(walk(), [](SampleEntry& entry) {
            settle(entry);
            markRemoved(entry);
        }));
    CHECK(store.recover().note == noteOf(AddonCode::StoreRebuilt, {0, 1, 0}));
    CHECK(store.words() == Names{"walk.0 received adopted"});
    CHECK(store.list().entries.front().settings.empty());
}

TEST_CASE("a second copy goes once the file in the folder of installed packages is proven",
          "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    const bool isTheSame = GENERATE(false, true);
    RecoveredStoreFixture store;
    const SampleEntry entry = entryOf(walk(), [](SampleEntry& changed) {
        settle(changed);
        changed.problem = "package.corrupt";
    });
    store.builder()
        .package("packages", walk())
        .package("received", isTheSame ? walk() : withOtherBytes(walk()));
    if (isRebuild) {
        store.builder().withoutIndex().earlierEntry(entry);
    } else {
        store.builder().entry(entry);
    }
    store.recover();
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(readFile(store.root() / in("packages", walk())) == walk().bytes);
    CHECK_FALSE(store.has(in("received", walk())));
    CHECK(store.isSettled());
}

TEST_CASE("a copy takes the place of a file that is not the package, received and switched off",
          "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    RecoveredStoreFixture store;
    const SamplePackage bad = withOtherBytes(walk());
    store.builder().package("packages", bad).package("received", walk());
    if (isRebuild) {
        store.builder().withoutIndex().earlierEntry(entryOf(walk(), settle));
    } else {
        store.builder().entry(entryOf(walk(), settle));
    }
    store.recover();
    CHECK(store.words() == Names{"walk.0 received"});
    CHECK(store.list().entries.front().settings.size() == 1);
    CHECK(readFile(store.root() / in("packages", walk())) == bad.bytes);
    CHECK(readFile(store.root() / in("received", walk())) == walk().bytes);
    CHECK(store.isSettled());
}

TEST_CASE("two copies stay when neither is the package or when one cannot be judged",
          "[addons][store]") {
    const SamplePackage bad = withOtherBytes(walk());
    RecoveredStoreFixture store;
    store.builder().entry(entryOf(walk(), switchOn));
    std::string expected = "walk.0 installed on";
    SECTION("neither is") {
        store.builder().package("packages", bad).package("received", bad);
        expected += " package.corrupt";
    }
    SECTION("the copy cannot be read") {
        store.builder().package("packages", bad).package("received", walk());
        store.disk().refuse({.kind = StoreCallKind::Open, .name = in("received", walk())}, kDenied,
                            kTriesToTheEnd);
        expected += " package.corrupt";
    }
    SECTION("the installed one cannot be read") {
        store.builder().package("packages", walk()).package("received", walk());
        store.disk().refuse({.kind = StoreCallKind::Open, .name = in("packages", walk())}, kDenied,
                            kTriesToTheEnd);
    }
    SECTION("the installed one is not on this device") {
        store.builder().package("packages", walk()).package("received", walk());
        store.disk().answerLook(in("packages", walk()), lookWith(FilePresence::NotLocal));
        expected += " package.not-local";
    }
    store.recover();
    CHECK(store.words() == Names{expected});
    CHECK(store.has(in("packages", walk())));
    CHECK(store.has(in("received", walk())));
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a proven file that is gone or changed before the deletion keeps its copy",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .entry(entryOf(walk(), [](SampleEntry& entry) { entry.problem = "package.corrupt"; }))
        .package("packages", walk())
        .package("received", walk());
    const bool isGone = GENERATE(false, true);
    const std::filesystem::path installed = store.root() / in("packages", walk());
    store.disk().refuseWhile({.kind = StoreCallKind::FlushFolder, .name = "."}, kFull, [&] {
        if (isGone) {
            std::filesystem::remove(installed);
        } else {
            std::filesystem::resize_file(installed, 3);
        }
        return true;
    });
    store.recover();
    CHECK(store.has(in("received", walk())));
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a copy that cannot be deleted stays for the next time", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).package("received", walk());
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    CHECK_FALSE(store.recover().refusal.has_value());
    CHECK(store.has(in("received", walk())));
    CHECK(store.isSettled() == false);
    CHECK_FALSE(store.has(in("received", walk())));
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("of two files of one name without an entry the received one is taken in",
          "[addons][store]") {
    const bool isBad = GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder()
        .package("packages", walk())
        .package("received", isBad ? withOtherBytes(walk()) : walk());
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.adopted == (isBad ? 0 : 1));
    CHECK(recovery.refused == (isBad ? 1 : 0));
    CHECK(store.words() == (isBad ? Names{} : Names{"walk.0 received adopted"}));
    CHECK(store.has(in("packages", walk())));
    CHECK(store.has(in("received", walk())));
    CHECK(store.isSettled());
}

TEST_CASE("a package whose id another entry has already stays without an entry",
          "[addons][store]") {
    RecoveredStoreFixture store;
    SampleEntry misnamed = entryOf(walk());
    misnamed.addon = "stroll";
    misnamed.problem = "package.missing";
    store.builder().entry(misnamed).package("received", walk());
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.refused == 1);
    CHECK_FALSE(recovery.refusal.has_value());
    CHECK(store.words() == Names{"stroll.0 installed package.missing"});
}

TEST_CASE("the list takes in two hundred and fifty-six entries and no more", "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    RecoveredStoreFixture store;
    std::vector<SamplePackage> packages;
    for (usize number = 0; number < StoreLimits::kMostEntries - 1; ++number) {
        packages.push_back(SamplePackage::of("many", static_cast<u16>(number)));
        store.builder().package("packages", packages.back());
        const SampleEntry entry =
            entryOf(packages.back(), number == 0 ? Edit(markRemoved) : Edit());
        if (isRebuild && number > 0) {
            store.builder().earlierEntry(entry);
        } else if (!isRebuild) {
            store.builder().entry(entry);
        }
    }
    store.builder().package("received", walk()).package("received", lamp());
    if (isRebuild) {
        store.builder().withoutIndex();
    }
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.adopted == (isRebuild ? 2 : 1));
    CHECK_FALSE(recovery.refusal.has_value());
    CHECK_FALSE(recovery.code.has_value());
    const Names words = store.words();
    CHECK(words.size() == StoreLimits::kMostEntries);
    CHECK(std::ranges::contains(words, "lamp.0 received adopted"));
    CHECK(store.has(in("received", walk())));
    CHECK(store.has(in(isRebuild ? "received" : "packages", packages.front())));
}

TEST_CASE(
    "a file with an earlier entry that finds no room in the list keeps the earlier list needed",
    "[addons][store]") {
    RecoveredStoreFixture store;
    for (usize number = 0; number < StoreLimits::kMostEntries; ++number) {
        store.builder().installed(SamplePackage::of("many", static_cast<u16>(number)));
    }
    store.builder().package("packages", walk()).earlierEntry(entryOf(walk(), settle));
    const StoreRecovery recovery = store.recover();
    CHECK(recovery.stillNeedsEarlierList);
    CHECK(recovery.restored == 0);
    CHECK(recovery.adopted == 0);
    CHECK(store.publishes() == 0);
    CHECK(store.has(in("packages", walk())));
}
