#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageInstallCommand.h"
#include "engine/addons/store/PackageRemovalCommand.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"

#ifdef _WIN32
#include "ReadDenied.h"
#endif

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Removal = std::variant<RemovedPackage, EntryWordRefusal, PublishRefusal>;

const Removal kUnknown = EntryWordRefusal{};
const std::optional<Finding> kLeftover = Finding{.code = AddonCode::StoreLeftover};

PackageId idOf(const SamplePackage& package) {
    return {.bytes = test::PlainIdentityBuilder(package.bytes).build().id};
}

RemovedPackage removed(const SamplePackage& package,
                       const std::optional<Finding>& note = std::nullopt) {
    return {.id = idOf(package), .note = note};
}

bool isRemoved(const Removal& removal) {
    return std::holds_alternative<RemovedPackage>(removal);
}

std::string inCapitals(std::string text) {
    std::ranges::transform(text, text.begin(), [](char letter) {
        return letter >= 'a' && letter <= 'z' ? static_cast<char>(letter - 'a' + 'A') : letter;
    });
    return text;
}

Edit withProblem(std::string_view problem) {
    return [problem](SampleEntry& entry) { entry.problem = problem; };
}

class RemovingStore : public test::opened::OpenedStoreFixture {
public:
    RemovingStore() : OpenedStoreFixture("package-removal") {}

    OpenStore& opened() {
        m_store.reset();
        m_store = open().store;
        REQUIRE(m_store != nullptr);
        m_callsBefore = disk().calls().size();
        return *m_store;
    }
    void close() { m_store.reset(); }

    Removal remove(std::string_view word) {
        const Expected<RemovedPackage, PackageRemovalRefusal> done =
            PackageRemovalCommand(*m_store).execute(word);
        return done
                   ? Removal(*done)
                   : std::visit([](const auto& refusal) { return Removal(refusal); }, done.error());
    }
    Removal remove(const SamplePackage& package) { return remove(package.id); }

    void put(std::string_view name, const SamplePackage& package) {
        scratch().file("store/" + std::string(name),
                       std::string(package.bytes.begin(), package.bytes.end()));
    }

    std::vector<StoreCall> callsOfTheAct() {
        const std::vector<StoreCall>& all = disk().calls();
        return {all.begin() + static_cast<std::ptrdiff_t>(m_callsBefore), all.end()};
    }

    const StoreIndexMemento& inMemory() const { return m_store->index(); }
    Names earlierWords() const { return wordsOf(readingOf(text(kEarlier)).index); }

private:
    std::unique_ptr<OpenStore> m_store;
    usize m_callsBefore = 0;
};

} // namespace

TEST_CASE("a removed add-on leaves the list and the disk, and every other name stays",
          "[addons][store]") {
    RemovingStore store;
    store.builder()
        .entry(entryOf(walk(), settle))
        .package("packages", walk())
        .installed(laterWalk())
        .received(lamp())
        .file("packages/readme.txt", "mine")
        .file("received/readme.txt", "mine")
        .file("incoming/readme.txt", "mine");
    const StoreEntry& first = store.opened().index().entries.front();
    REQUIRE(first.enabled);
    FolderSnapshot expected = store.picture();
    CHECK(store.remove(walk()) == Removal(removed(walk())));
    CHECK(wordsOf(store.inMemory()) == Names{"walk.7 installed", "lamp.0 received"});
    CHECK(store.list() == store.inMemory());
    CHECK(store.earlierWords() == store.words());

    const auto isTheStores = [](const test::SnapshotEntry& entry) {
        return entry.name == kIndex || entry.name == kEarlier ||
               entry.name == std::filesystem::path(in("packages", walk()));
    };
    std::erase_if(expected.entries, isTheStores);
    FolderSnapshot now = store.picture();
    CHECK(std::erase_if(now.entries, isTheStores) == 2);
    CHECK(now == expected);

    store.close();
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.7 installed", "lamp.0 received"});
}

TEST_CASE("an add-on can be removed whatever its state is", "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk());
    SECTION("installed and off") {
        store.builder().installed(maze());
    }
    SECTION("installed and on") {
        store.builder().switchedOn(maze());
    }
    SECTION("received and off") {
        store.builder().received(maze());
    }
    SECTION("received and on") {
        store.builder()
            .entry(entryOf(maze(),
                           [](SampleEntry& entry) {
                               receive(entry);
                               switchOn(entry);
                           }))
            .package("received", maze());
    }
    SECTION("damaged") {
        store.builder().entry(entryOf(maze(), withProblem("package.corrupt")));
        store.builder().package("packages", withOtherBytes(maze()));
    }
    SECTION("not on this device") {
        store.builder().installed(maze());
        store.disk().answerLook(in("packages", maze()), lookWith(FilePresence::NotLocal));
    }
    SECTION("missing, with its folder made again") {
        store.builder().entry(entryOf(maze(), withProblem("package.missing")));
    }
    store.opened();
    REQUIRE(store.inMemory().entries.size() == 2);
    CHECK(store.remove(maze()) == Removal(removed(maze())));
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(store.list() == store.inMemory());
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK_FALSE(store.has(in("received", maze())));
    CHECK(store.has(in("packages", walk())));
}

TEST_CASE("a removal deletes the copy in the other folder too", "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).installed(maze());
    store.opened();
    store.put(in("received", maze()), maze());
    CHECK(store.remove(maze()) == Removal(removed(maze())));
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK_FALSE(store.has(in("received", maze())));
    store.close();
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a word that is not the whole id of a live entry removes nothing", "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).tombstone(maze());
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    store.opened();
    const std::string word = GENERATE_COPY(std::string(), std::string("walk"), walk().fileName(),
                                           walk().id.substr(0, 16), inCapitals(walk().id),
                                           std::string(lamp().id), std::string(maze().id));
    CAPTURE(word);
    const FolderSnapshot before = store.picture();
    CHECK(store.remove(word) == kUnknown);
    CHECK(store.callsOfTheAct().empty());
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that was removed cannot be removed again", "[addons][store]") {
    const bool isFileHeld = GENERATE(false, true);
    CAPTURE(isFileHeld);
    RemovingStore store;
    store.builder().installed(maze());
    store.opened();
    if (isFileHeld) {
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    REQUIRE(isRemoved(store.remove(maze())));
    CHECK(store.remove(maze()) == kUnknown);
}

TEST_CASE("an add-on whose file stays for now is removed, and the next opening deletes the file",
          "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).entry(entryOf(maze(), settle)).package("packages", maze());
    store.opened();
    bool isFileThere = true;
    bool isAnotherLock = false;
    SECTION("the deletion is refused to the end") {
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    SECTION("its folder cannot be listed") {
        store.disk().refuse({.kind = StoreCallKind::List, .name = "packages"}, kDenied);
    }
    SECTION("the other folder cannot be listed") {
        store.disk().refuse({.kind = StoreCallKind::List, .name = "received"}, kDenied);
        isFileThere = false;
    }
    SECTION("the lock is another one by then") {
        isAnotherLock = true;
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock, .nth = 3}, kFull,
                                 [&] { return isAnotherLock; });
    }
    CHECK(store.remove(maze()) == Removal(removed(maze(), kLeftover)));
    CHECK(store.has(in("packages", maze())) == isFileThere);
    CHECK(store.words() == Names{"walk.0 installed on", "maze.0 installed removing"});
    CHECK(store.list() == store.inMemory());
    CHECK(store.earlierWords() == Names{"walk.0 installed on"});

    store.close();
    isAnotherLock = false;
    CHECK(store.open().store != nullptr);
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a file that is refused for a moment is deleted all the same", "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(maze());
    store.opened();
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd - 1);
    CHECK(store.remove(maze()) == Removal(removed(maze())));
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(store.words().empty());
}

TEST_CASE("a file that the system itself keeps from being deleted goes when it is let go",
          "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).switchedOn(maze());
    store.opened();
    {
#ifdef _WIN32
        const test::ReadDenied holder(store.root() / in("packages", maze()));
#else
        const std::filesystem::path folder = store.root() / "packages";
        std::filesystem::permissions(folder, std::filesystem::perms::owner_read |
                                                 std::filesystem::perms::owner_exec);
#endif
        const Removal done = store.remove(maze());
#ifndef _WIN32
        std::filesystem::permissions(folder, std::filesystem::perms::owner_all);
#endif
        CHECK(done == Removal(removed(maze(), kLeftover)));
        CHECK(store.has(in("packages", maze())));
    }
    CHECK(store.words() == Names{"walk.0 installed on", "maze.0 installed removing"});
    store.close();
    CHECK(store.open().store != nullptr);
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(store.has(in("packages", walk())));
}

TEST_CASE("an add-on whose folder is lost stays marked as going until the folder is back",
          "[addons][store]") {
    RemovingStore store;
    store.builder().entry(entryOf(maze(), settle)).withoutFolder("packages");
    store.opened();
    CHECK(store.remove(maze()) == Removal(removed(maze(), kLeftover)));
    CHECK(store.words() == Names{"maze.0 installed removing package.missing"});
    store.close();
    store.put(in("packages", maze()), maze());
    CHECK(store.open().store != nullptr);
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(store.words().empty());
}

TEST_CASE("a file whose name differs only in case is the player's and stays", "[addons][store]") {
    RemovingStore store;
    const std::string name = inCapitals(maze().fileName());
    store.builder()
        .entry(entryOf(maze(), withProblem("package.missing")))
        .file("packages/" + name, "mine");
    store.opened();
    const FolderSnapshot before = store.picture();
    REQUIRE(wordsOf(store.inMemory()) == Names{"maze.0 installed package.missing"});
    CHECK(store.remove(maze()) == Removal(removed(maze())));
    CHECK(store.words().empty());
    CHECK(store.text("packages/" + name) == "mine");
    CHECK(std::ranges::contains(store.picture().entries, std::filesystem::path("packages") / name,
                                &test::SnapshotEntry::name));
    CHECK(store.picture().entries.size() == before.entries.size());
}

TEST_CASE("a removal leaves the file of another removed add-on to the next opening",
          "[addons][store]") {
    RemovingStore store;
    store.builder().tombstone(maze()).installed(cave());
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    store.opened();
    CHECK(store.remove(cave()) == Removal(removed(cave())));
    CHECK(store.words() == Names{"maze.0 installed removing"});
    CHECK(store.has(in("packages", maze())));
    CHECK_FALSE(store.has(in("packages", cave())));
}

TEST_CASE("an earlier list that cannot be changed nor deleted ends the removal before it begins",
          "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).installed(maze());
    store.opened();
    const FolderSnapshot before = store.picture();
    const StoreIndexMemento listed = store.inMemory();
    PublishRefusal expected{
        .code = AddonCode::StoreUnwritable, .step = PublishStep::CreatePending, .refusal = kDenied};
    SECTION("the system refuses both") {
        store.disk().refuse({.kind = StoreCallKind::Create}, kDenied, kTriesToTheEnd);
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    SECTION("the lock is another one") {
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
        expected = {.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock};
    }
    CHECK(store.remove(maze()) == Removal(expected));
    CHECK(store.picture() == before);
    CHECK(store.inMemory() == listed);
}

TEST_CASE("a list that cannot be written keeps the add-on and its file", "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).switchedOn(maze());
    store.opened();
    const std::string former = store.text(kIndex);
    const StoreIndexMemento listed = store.inMemory();
    store.disk().refuse({.kind = StoreCallKind::Replace, .name = "index.json"}, kDenied,
                        kTriesToTheEnd);
    CHECK(store.remove(maze()) == Removal(PublishRefusal{.code = AddonCode::StoreUnwritable,
                                                         .step = PublishStep::Replace,
                                                         .refusal = kDenied}));
    CHECK(store.text(kIndex) == former);
    CHECK(store.inMemory() == listed);
    CHECK(store.has(in("packages", maze())));
    CHECK(std::ranges::none_of(store.callsOfTheAct(), [](const StoreCall& call) {
        return call.kind == StoreCallKind::Remove &&
               call.name.parent_path() == std::filesystem::path("packages");
    }));
}

TEST_CASE("a removal whose entry cannot leave the list has succeeded, and the log says so",
          "[addons][store]") {
    RemovingStore store;
    store.builder().switchedOn(walk()).switchedOn(maze());
    store.opened();
    store.disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new", .nth = 2}, kFull);
    std::optional<Removal> done;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { done = store.remove(maze()); });
    CHECK(done == Removal(removed(maze())));
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().contains("next opening"));
    CHECK(warnings.front().contains("store.unwritable"));
    CHECK(store.words() == Names{"walk.0 installed on", "maze.0 installed removing"});
    CHECK_FALSE(store.has(in("packages", maze())));
    store.close();
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("what was removed does not come back with a lost list", "[addons][store]") {
    const bool isFileHeld = GENERATE(false, true);
    CAPTURE(isFileHeld);
    RemovingStore store;
    store.builder().switchedOn(walk()).entry(entryOf(maze(), settle)).package("packages", maze());
    store.opened();
    if (isFileHeld) {
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    REQUIRE(isRemoved(store.remove(maze())));
    store.close();
    store.put(in("packages", maze()), maze());
    REQUIRE(std::filesystem::remove(store.root() / kIndex));
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.0 installed on", "maze.0 received adopted"});
    CHECK(store.list().entries.back().settings.empty());
}

TEST_CASE("an add-on that was removed is installed anew without its old settings",
          "[addons][store]") {
    const bool isFileHeld = GENERATE(false, true);
    CAPTURE(isFileHeld);
    RemovingStore store;
    store.builder().entry(entryOf(maze(), settle)).package("packages", maze());
    store.opened();
    if (isFileHeld) {
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    }
    REQUIRE(isRemoved(store.remove(maze())));
    store.close();
    store.scratch().file("arriving.gwad", std::string(maze().bytes.begin(), maze().bytes.end()));
    const auto done =
        PackageInstallCommand(store.means(), test::opened::installationBeside(store.root()))
            .execute(
                {.source = store.root().parent_path() / "arriving.gwad", .store = store.root()});
    REQUIRE(done.has_value());
    CHECK(done->changed);
    CHECK(store.words() == Names{"maze.0 installed"});
    CHECK(store.list().entries.front().settings.empty());
}
