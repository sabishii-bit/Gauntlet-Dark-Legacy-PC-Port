#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderRuleChain.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCallKind;

namespace {

using Entries = std::vector<SampleEntry>;
using Names = std::vector<std::string>;
using Change = std::function<void(SampleEntry&)>;

constexpr SystemRefusal kRefusal{.number = 5};

FileLook lookWith(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

FileLook unreadable() {
    return {.presence = FilePresence::Unreadable, .length = 0, .refusal = kRefusal};
}

const SamplePackage& maze() {
    static const SamplePackage kPackage = SamplePackage::of("maze");
    return kPackage;
}

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

std::string folderOf(std::string_view state) {
    return state == "installed" ? "packages" : "received";
}

std::string otherFolderOf(std::string_view state) {
    return state == "installed" ? "received" : "packages";
}

std::string fileIn(std::string_view folder, const SamplePackage& package) {
    return std::string(folder) + "/" + package.fileName();
}

std::string inCapitals(std::string text) {
    std::ranges::transform(text, text.begin(), [](char character) {
        return character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A')
                                                    : character;
    });
    return text;
}

SampleEntry entryOf(const SamplePackage& package, std::string_view state) {
    SampleEntry entry(package);
    entry.state = state;
    entry.enabled = true;
    entry.adopted = state == "received";
    entry.added = test::kSampleDay - 9;
    entry.used = test::kSampleDay - 3;
    entry.settings = {{.name = "pace", .json = "7"}};
    entry.lastRun = "package.corrupt";
    entry.carried = {{.name = "later", .json = "[1,2]"}};
    return entry;
}

SampleEntry changed(SampleEntry entry, const Change& change) {
    change(entry);
    return entry;
}

StoreIndexMemento indexOf(const Entries& entries) {
    const IndexReading reading = StoreIndexReadBuilder::build(
        test::StoreFolderBuilder::indexText(entries), kFirstGameWithAStore, test::kSampleDay);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.dropped == 0);
    return reading.index;
}

Names textsOf(const std::vector<StoredPackageName>& names) {
    Names texts;
    for (const StoredPackageName& name : names) {
        texts.push_back(StoredNameAdapter::textOf(name));
    }
    return texts;
}

Names addonsOf(const std::vector<StoreEntryIdentity>& identities) {
    Names addons;
    for (const StoreEntryIdentity& identity : identities) {
        addons.push_back(identity.addon.text());
    }
    return addons;
}

Names placesOf(const std::vector<UnlistedPackage>& unlisted) {
    Names places;
    for (const UnlistedPackage& package : unlisted) {
        const bool isReceived = package.place.folder == PackageFolder::Received;
        places.push_back((isReceived ? "received/" : "packages/") +
                         StoredNameAdapter::textOf(package.place.name));
    }
    return places;
}

class ReconciledStore {
public:
    explicit ReconciledStore(std::string_view name)
        : m_scratch(name), m_builder(m_scratch.path() / "store"),
          m_disk(m_platform, m_scratch.path() / "store") {
        m_builder.withoutIndex();
    }

    test::StoreFolderBuilder& layout() { return m_builder; }
    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }

    FolderReconciliation reconcile(const Entries& entries) {
        if (!std::exchange(m_isBuilt, true)) {
            m_builder.build();
        }
        const test::FolderSnapshot before = test::FolderSnapshotBuilder::build(m_scratch.path());
        const StoreFolderListing folders =
            StoreFolderIterator::list(StoreFolderFacade(m_disk, m_scratch.path() / "store"));
        FolderReconciliation reconciled = FolderRuleChain::reconcile(folders, indexOf(entries));
        CHECK(test::FolderSnapshotBuilder::build(m_scratch.path()) == before);
        CHECK(reconciled.index.keepsItsLimits());

        const FolderReconciliation again = FolderRuleChain::reconcile(folders, reconciled.index);
        CHECK(again.index == reconciled.index);
        CHECK(again.dropped.empty());
        CHECK(again.toMoveToReceived == reconciled.toMoveToReceived);
        CHECK(again.unlisted == reconciled.unlisted);
        CHECK(again.untaken == reconciled.untaken);
        CHECK(again.code == reconciled.code);
        return reconciled;
    }

private:
    test::HostileFolderBuilder m_scratch;
    test::StoreFolderBuilder m_builder;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    bool m_isBuilt = false;
};

void checkNothingToDo(const FolderReconciliation& reconciled) {
    CHECK(reconciled.dropped.empty());
    CHECK(reconciled.toMoveToReceived.empty());
    CHECK(reconciled.copiesInReceived.empty());
    CHECK(reconciled.unlisted.empty());
}

} // namespace

TEST_CASE("an entry whose file lies in the folder of its state stands as it is",
          "[addons][store]") {
    ReconciledStore store("rule-stands");
    store.layout().package("packages", maze()).package("received", walk());
    const std::string problem = GENERATE("", "package.corrupt", "package.unreadable");
    CAPTURE(problem);
    const Change withProblem = [&](SampleEntry& entry) { entry.problem = problem; };
    const Entries entries{changed(entryOf(walk(), "received"), withProblem),
                          changed(entryOf(maze(), "installed"), withProblem)};

    const FolderReconciliation reconciled = store.reconcile(entries);

    CHECK(reconciled.index == indexOf(entries));
    checkNothingToDo(reconciled);
    CHECK(reconciled.untaken == 0);
    CHECK(reconciled.code == std::nullopt);
}

TEST_CASE("an installed add-on whose file lies only among the received ones becomes received",
          "[addons][store]") {
    ReconciledStore store("rule-now-received");
    store.layout().package("received", maze());
    if (GENERATE(false, true)) {
        store.layout().withoutFolder("packages");
    }
    const SampleEntry entry = entryOf(maze(), "installed");

    const FolderReconciliation reconciled = store.reconcile({entry});

    CHECK(reconciled.index == indexOf({changed(entry, [](SampleEntry& received) {
              received.state = "received";
              received.enabled = false;
          })}));
    checkNothingToDo(reconciled);
    CHECK(reconciled.untaken == 0);
}

TEST_CASE("a received add-on whose file lies only among the player's is switched off and its file "
          "is to be moved",
          "[addons][store]") {
    ReconciledStore store("rule-to-move");
    store.layout().package("packages", maze());
    if (GENERATE(false, true)) {
        store.layout().withoutFolder("received");
    }
    const SampleEntry entry = entryOf(maze(), "received");

    const FolderReconciliation reconciled = store.reconcile({entry});

    CHECK(reconciled.index ==
          indexOf({changed(entry, [](SampleEntry& received) { received.enabled = false; })}));
    CHECK(textsOf(reconciled.toMoveToReceived) == Names{maze().fileName()});
    CHECK(reconciled.dropped.empty());
    CHECK(reconciled.unlisted.empty());
    CHECK(reconciled.untaken == 0);
}

TEST_CASE(
    "of two copies the one in the folder of the state is the entry's and the other is counted",
    "[addons][store]") {
    ReconciledStore store("rule-two-copies");
    store.layout().package("packages", maze()).package("received", maze());
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);

    SECTION("two files") {
        const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});
        CHECK(reconciled.index == indexOf({entryOf(maze(), state)}));
        CHECK(textsOf(reconciled.copiesInReceived) ==
              (state == "installed" ? Names{maze().fileName()} : Names{}));
        CHECK(reconciled.toMoveToReceived.empty());
        CHECK(reconciled.unlisted.empty());
        CHECK(reconciled.untaken == 1);
    }
    SECTION("a link beside the file is counted and is no copy") {
        store.disk().answerLook(fileIn(otherFolderOf(state), maze()), lookWith(FilePresence::Link));
        const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});
        CHECK(reconciled.copiesInReceived.empty());
        CHECK(reconciled.untaken == 1);
    }
    SECTION("a folder beside the file is not counted") {
        store.disk().answerLook(fileIn(otherFolderOf(state), maze()),
                                lookWith(FilePresence::Folder));
        const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});
        CHECK(reconciled.copiesInReceived.empty());
        CHECK(reconciled.untaken == 0);
    }
}

TEST_CASE("an entry whose file is gone from a folder that was listed to its end is dropped",
          "[addons][store]") {
    ReconciledStore store("rule-dropped");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);
    const SamplePackage lantern = SamplePackage::of("lantern");
    store.layout().package(folderOf(state), walk()).package(folderOf(state), lantern);

    SECTION("both folders are there") {}
    SECTION("the other folder is not there") {
        store.layout().withoutFolder(otherFolderOf(state));
    }
    SECTION("the name was listed and is gone") {
        store.layout().package(folderOf(state), maze());
        store.disk().answerLook(fileIn(folderOf(state), maze()), lookWith(FilePresence::Absent));
    }
    const FolderReconciliation reconciled =
        store.reconcile({entryOf(walk(), state), entryOf(maze(), state), entryOf(lantern, state)});

    CHECK(reconciled.index == indexOf({entryOf(walk(), state), entryOf(lantern, state)}));
    REQUIRE(addonsOf(reconciled.dropped) == Names{"maze"});
    CHECK(reconciled.dropped.front().id == indexOf({entryOf(maze(), state)}).entries.front().id);
    CHECK(reconciled.unlisted.empty());
    CHECK(reconciled.untaken == 0);
    CHECK(reconciled.code == std::nullopt);
}

TEST_CASE("an entry whose folder is lost stays in its place and is marked as missing",
          "[addons][store]") {
    ReconciledStore store("rule-lost-folder");
    const std::string state = GENERATE("installed", "received");
    const bool bothAreLost = GENERATE(false, true);
    CAPTURE(state, bothAreLost);
    store.layout().withoutFolder(folderOf(state));
    if (bothAreLost) {
        store.layout().withoutFolder(otherFolderOf(state));
    }
    const Entries entries{entryOf(maze(), state), entryOf(walk(), state)};

    const FolderReconciliation reconciled = store.reconcile(entries);

    const Change missing = [](SampleEntry& entry) { entry.problem = "package.missing"; };
    CHECK(reconciled.index ==
          indexOf({changed(entries.front(), missing), changed(entries.back(), missing)}));
    checkNothingToDo(reconciled);
    CHECK(reconciled.code == std::nullopt);
}

TEST_CASE("an entry that was marked as missing outlives a folder that came back empty",
          "[addons][store]") {
    ReconciledStore store("rule-still-missing");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);
    const SampleEntry marked = changed(
        entryOf(maze(), state), [](SampleEntry& entry) { entry.problem = "package.missing"; });

    SECTION("its file is still away") {
        const FolderReconciliation reconciled = store.reconcile({marked});
        CHECK(reconciled.index == indexOf({marked}));
        checkNothingToDo(reconciled);
    }
    SECTION("its file is back") {
        store.layout().package(folderOf(state), maze());
        const FolderReconciliation reconciled = store.reconcile({marked});
        CHECK(reconciled.index == indexOf({entryOf(maze(), state)}));
        checkNothingToDo(reconciled);
    }
}

TEST_CASE("an entry whose folder is lost is marked as missing also when the other folder cannot be "
          "read, and outlives both when they come back empty",
          "[addons][store]") {
    ReconciledStore store("rule-lost-and-unreadable");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);
    store.layout().withoutFolder(folderOf(state));
    store.disk().refuse({.kind = StoreCallKind::List, .name = otherFolderOf(state)}, kRefusal);
    const StoreIndexMemento marked = indexOf({changed(
        entryOf(maze(), state), [](SampleEntry& entry) { entry.problem = "package.missing"; })});

    const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});

    CHECK(reconciled.index == marked);
    checkNothingToDo(reconciled);
    CHECK(reconciled.code == AddonCode::StoreIncomplete);

    StoreFolderListing cameBackEmpty;
    cameBackEmpty.packages.folder = lookWith(FilePresence::Folder);
    cameBackEmpty.received.folder = lookWith(FilePresence::Folder);
    const FolderReconciliation later = FolderRuleChain::reconcile(cameBackEmpty, reconciled.index);

    CHECK(later.index == marked);
    checkNothingToDo(later);
    CHECK(later.code == std::nullopt);
}

TEST_CASE("a folder that cannot be read keeps every entry as it is, and the store is incomplete",
          "[addons][store]") {
    ReconciledStore store("rule-unreadable-folder");
    const std::string state = GENERATE("installed", "received");
    const std::string folder = GENERATE("packages", "received");
    CAPTURE(state, folder);
    const Entries entries{entryOf(maze(), state)};

    SECTION("its file is not seen") {
        store.disk().refuse({.kind = StoreCallKind::List, .name = folder}, kRefusal);
    }
    SECTION("its file is seen in the folder that can be read") {
        store.layout().package(folder == "packages" ? "received" : "packages", maze());
        store.disk().refuse({.kind = StoreCallKind::List, .name = folder}, kRefusal);
    }
    SECTION("the folder is something else") {
        const FilePresence presence =
            GENERATE(FilePresence::File, FilePresence::Link, FilePresence::Other);
        store.disk().answerLook(folder, lookWith(presence));
    }
    const FolderReconciliation reconciled = store.reconcile(entries);

    CHECK(reconciled.index == indexOf(entries));
    checkNothingToDo(reconciled);
    CHECK(reconciled.untaken == 0);
    CHECK(reconciled.code == AddonCode::StoreIncomplete);
}

TEST_CASE("a file whose name differs only in case is left alone and counted, and its entry stays",
          "[addons][store]") {
    ReconciledStore store("rule-other-case");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);

    SECTION("in the folder of its state") {
        store.layout().file(folderOf(state) + "/" + inCapitals(maze().fileName()), "x");
        const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});
        CHECK(reconciled.index == indexOf({changed(entryOf(maze(), state), [](SampleEntry& entry) {
                  entry.problem = "package.missing";
              })}));
        checkNothingToDo(reconciled);
        CHECK(reconciled.untaken == 1);
    }
    SECTION("in the other folder it is only a stranger") {
        store.layout().file(otherFolderOf(state) + "/" + inCapitals(maze().fileName()), "x");
        const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), state)});
        CHECK(reconciled.index == indexOf({}));
        CHECK(addonsOf(reconciled.dropped) == Names{"maze"});
        CHECK(reconciled.untaken == 1);
    }
}

TEST_CASE("an entry says what stands at its file's name when that is no file of this device",
          "[addons][store]") {
    ReconciledStore store("rule-what-stands");
    const std::string state = GENERATE("installed", "received");
    const auto [presence, problem] =
        GENERATE(std::pair{FilePresence::NotLocal, "package.not-local"},
                 std::pair{FilePresence::Link, "package.not-regular"},
                 std::pair{FilePresence::Folder, "package.not-regular"},
                 std::pair{FilePresence::Other, "package.not-regular"});
    const std::string before = GENERATE("", "package.missing", "package.corrupt");
    CAPTURE(state, problem, before);
    const Change marked = [&](SampleEntry& entry) { entry.problem = problem; };
    const SampleEntry entry =
        changed(entryOf(maze(), state), [&](SampleEntry& earlier) { earlier.problem = before; });

    SECTION("in the folder of its state") {
        store.layout().package(folderOf(state), maze());
        store.disk().answerLook(fileIn(folderOf(state), maze()), lookWith(presence));
        const FolderReconciliation reconciled = store.reconcile({entry});
        CHECK(reconciled.index == indexOf({changed(entry, marked)}));
        checkNothingToDo(reconciled);
    }
    SECTION("in the other folder it is not moved") {
        store.layout().package(otherFolderOf(state), maze());
        store.disk().answerLook(fileIn(otherFolderOf(state), maze()), lookWith(presence));
        const FolderReconciliation reconciled = store.reconcile({entry});
        CHECK(reconciled.index == indexOf({changed(entry, [&](SampleEntry& received) {
                  received.state = "received";
                  received.enabled = false;
                  received.problem = problem;
              })}));
        checkNothingToDo(reconciled);
    }
}

TEST_CASE("a plain file at its name again takes the mark of its place off the entry",
          "[addons][store]") {
    ReconciledStore store("rule-mark-off");
    store.layout().package("packages", maze());
    const std::string problem =
        GENERATE("package.missing", "package.not-local", "package.not-regular");
    CAPTURE(problem);

    const FolderReconciliation reconciled = store.reconcile({changed(
        entryOf(maze(), "installed"), [&](SampleEntry& entry) { entry.problem = problem; })});

    CHECK(reconciled.index == indexOf({entryOf(maze(), "installed")}));
}

TEST_CASE("a file that the system does not let be looked at changes nothing in its entry",
          "[addons][store]") {
    ReconciledStore store("rule-unreadable-file");
    const std::string problem = GENERATE("", "package.not-local");
    store.layout().package("packages", maze());
    store.disk().answerLook(fileIn("packages", maze()), unreadable());
    const SampleEntry entry = changed(entryOf(maze(), "installed"),
                                      [&](SampleEntry& marked) { marked.problem = problem; });

    const FolderReconciliation reconciled = store.reconcile({entry});

    CHECK(reconciled.index == indexOf({entry}));
    checkNothingToDo(reconciled);
    CHECK(reconciled.code == std::nullopt);
}

TEST_CASE("an entry that is being removed stays as it is and keeps its files out of the count",
          "[addons][store]") {
    ReconciledStore store("rule-tombstone");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);
    const SampleEntry tombstone = changed(entryOf(maze(), state), [](SampleEntry& entry) {
        entry.enabled = false;
        entry.removing = true;
    });

    SECTION("its file lies in both folders") {
        store.layout().package("packages", maze()).package("received", maze());
    }
    SECTION("its file lies in the other folder") {
        store.layout().package(otherFolderOf(state), maze());
    }
    SECTION("its file is gone") {}
    SECTION("its folder is lost") {
        store.layout().withoutFolder(folderOf(state));
    }
    const FolderReconciliation reconciled = store.reconcile({tombstone});

    CHECK(reconciled.index == indexOf({tombstone}));
    checkNothingToDo(reconciled);
    CHECK(reconciled.untaken == 0);
}

TEST_CASE("the files without an entry are told by name, the received one first, and counted with "
          "the strangers",
          "[addons][store]") {
    ReconciledStore store("rule-unlisted");
    const SamplePackage lantern = SamplePackage::of("lantern");
    const SamplePackage tower = SamplePackage::of("tower");
    store.layout()
        .package("packages", maze())
        .package("packages", walk())
        .package("received", walk())
        .package("received", lantern)
        .package("packages", tower)
        .file("packages/letter.txt", "x")
        .file("received/letter.txt", "x");
    store.disk().answerLook(fileIn("packages", tower), lookWith(FilePresence::Folder));

    const FolderReconciliation reconciled = store.reconcile({entryOf(maze(), "installed")});

    CHECK(reconciled.index == indexOf({entryOf(maze(), "installed")}));
    REQUIRE(placesOf(reconciled.unlisted) ==
            Names{fileIn("received", lantern), fileIn("packages", tower),
                  fileIn("received", walk()), fileIn("packages", walk())});
    CHECK(reconciled.unlisted.front().look.length == lantern.bytes.size());
    CHECK(reconciled.unlisted.at(1).look == lookWith(FilePresence::Folder));
    CHECK(reconciled.untaken == 5);
}

TEST_CASE("the count of the files that are left alone stops at its limit", "[addons][store]") {
    const auto [inPackages, inReceived, count] =
        GENERATE(std::tuple{StoreLimits::kMostCountedStrangers - 2, usize{1},
                            StoreLimits::kMostCountedStrangers - 1},
                 std::tuple{usize{1}, StoreLimits::kMostCountedStrangers,
                            StoreLimits::kMostCountedStrangers});
    StoreFolderListing folders;
    folders.packages.folder = lookWith(FilePresence::Folder);
    folders.received.folder = lookWith(FilePresence::Folder);
    folders.packages.strangers = inPackages;
    folders.received.strangers = inReceived;

    CHECK(FolderRuleChain::reconcile(folders, indexOf({})).untaken == count);
}

TEST_CASE("what the list says beside its entries passes through the rule", "[addons][store]") {
    StoreFolderListing folders;
    folders.packages.folder = lookWith(FilePresence::Folder);
    folders.received.folder = lookWith(FilePresence::Folder);
    StoreIndexMemento index = indexOf({entryOf(maze(), "installed")});
    index.minGame = {1, 2, 3};
    index.carried = {{.key = "later", .json = "true"}};
    StoreIndexMemento expected = index;
    expected.entries.clear();

    CHECK(FolderRuleChain::reconcile(folders, index).index == expected);
}
