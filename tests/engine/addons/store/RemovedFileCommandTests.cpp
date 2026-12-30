#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RemovedFileCommand.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/platform/FilePresenceAdapter.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

StoreEntry removalOf(const SamplePackage& package, std::string_view state = "installed") {
    return readingOf(textOf({entryOf(package,
                                     [state](test::SampleEntry& entry) {
                                         entry.removing = true;
                                         entry.state = state;
                                     })}))
        .index.entries.front();
}

class SweptStore : public test::opened::OpenedStoreFixture {
public:
    SweptStore() : OpenedStoreFixture("removed-file") { builder().switchedOn(walk()); }

    OpenStore& opened() {
        m_store = open().store;
        REQUIRE(m_store != nullptr);
        return *m_store;
    }

    void put(std::string_view folder, const SamplePackage& package) {
        scratch().file("store/" + in(folder, package),
                       std::string(package.bytes.begin(), package.bytes.end()));
    }

    static bool isFinished(const OpenStore& store, const StoreEntry& entry) {
        return RemovedFileCommand(store.folder(), store.means().retries(), store.lock())
            .execute(entry, store.index(), StoreFolderIterator::list(store.folder()));
    }

private:
    std::unique_ptr<OpenStore> m_store;
};

} // namespace

TEST_CASE("the file of a removed package is deleted wherever it lies, and its folder is flushed",
          "[addons][store]") {
    const std::string state = GENERATE("installed", "received");
    const std::vector<std::string> folders = GENERATE(
        std::vector<std::string>{}, std::vector<std::string>{"packages"},
        std::vector<std::string>{"received"}, std::vector<std::string>{"packages", "received"});
    CAPTURE(state, folders);
    SweptStore store;
    const OpenStore& opened = store.opened();
    for (const std::string& folder : folders) {
        store.put(folder, maze());
    }
    CHECK(SweptStore::isFinished(opened, removalOf(maze(), state)));
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK_FALSE(store.has(in("received", maze())));
    CHECK(store.has(in("packages", walk())));
    std::vector<std::string> flushed;
    for (const StoreCall& call : store.disk().calls()) {
        if (call.kind == StoreCallKind::FlushFolder && call.name != ".") {
            flushed.push_back(call.name.string());
        }
    }
    CHECK(flushed == folders);
}

TEST_CASE("no file is deleted for an entry that is not being removed", "[addons][store]") {
    SweptStore store;
    const OpenStore& opened = store.opened();
    CHECK_FALSE(SweptStore::isFinished(opened, opened.index().entries.front()));
    CHECK(store.has(in("packages", walk())));
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a file that a live entry names stays for the removed one", "[addons][store]") {
    SweptStore store;
    const OpenStore& opened = store.opened();
    CHECK(SweptStore::isFinished(opened, removalOf(walk())));
    CHECK(store.has(in("packages", walk())));
    CHECK(store.calls(StoreCallKind::Remove).empty());
}

TEST_CASE("a removal is not finished while its file may still be there", "[addons][store]") {
    SweptStore store;
    store.builder().installed(cave());
    const OpenStore& opened = store.opened();
    store.put("packages", maze());
    bool isTold = false;
    SECTION("the deletion is refused to the end") {
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
        isTold = true;
    }
    SECTION("the file cannot be looked at") {
        store.disk().answerLook(in("packages", maze()), lookWith(FilePresence::Unreadable));
        isTold = true;
    }
    SECTION("a folder cannot be listed") {
        const std::string folder = GENERATE("packages", "received");
        CAPTURE(folder);
        store.disk().refuse({.kind = StoreCallKind::List, .name = folder}, kDenied);
        if (folder == "received") {
            CHECK_FALSE(SweptStore::isFinished(opened, removalOf(maze())));
            CHECK_FALSE(store.has(in("packages", maze())));
            return;
        }
    }
    SECTION("the lock is another one by then") {
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
    }
    bool isFinished = true;
    const std::vector<std::string> warnings = test::warningsWhile(
        [&] { isFinished = SweptStore::isFinished(opened, removalOf(maze())); });
    CHECK_FALSE(isFinished);
    CHECK(store.has(in("packages", maze())));
    CHECK(warnings.size() == (isTold ? 1U : 0U));
    CHECK(std::ranges::all_of(warnings, [](const std::string& warning) {
        return warning.contains(maze().fileName()) && warning.contains("store.leftover");
    }));
}

TEST_CASE("a removal waits for the folder of its state and not for the other one",
          "[addons][store]") {
    const std::string lost = GENERATE("packages", "received");
    const std::string state = GENERATE("installed", "received");
    CAPTURE(lost, state);
    SweptStore store;
    const OpenStore& opened = store.opened();
    REQUIRE(std::filesystem::remove(store.root() / in("packages", walk())));
    REQUIRE(std::filesystem::remove(store.root() / lost));
    CHECK(SweptStore::isFinished(opened, removalOf(maze(), state)) ==
          ((lost == "packages") != (state == "installed")));
}

TEST_CASE("a refused flush after a deletion does not keep the removal", "[addons][store]") {
    SweptStore store;
    const OpenStore& opened = store.opened();
    store.put("packages", maze());
    store.disk().refuse({.kind = StoreCallKind::FlushFolder, .name = "packages"}, kFull);
    bool isFinished = false;
    const std::vector<std::string> warnings = test::warningsWhile(
        [&] { isFinished = SweptStore::isFinished(opened, removalOf(maze())); });
    CHECK(isFinished);
    CHECK_FALSE(store.has(in("packages", maze())));
    CHECK(warnings.size() == 1);
}
