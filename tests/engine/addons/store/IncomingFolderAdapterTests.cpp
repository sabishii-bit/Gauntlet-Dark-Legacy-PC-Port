#include <algorithm>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IncomingFolderAdapter.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);
constexpr SystemRefusal kGone = refusalOf(RefusalMeaning::Gone);
#ifdef _WIN32
constexpr SystemRefusal kExists{.number = 183};
#else
constexpr SystemRefusal kExists{.number = EEXIST};
#endif

constexpr usize kTriesToTheEnd = 41;
constexpr std::string_view kFirst = "incoming/0123456789abcdef.part";
constexpr std::string_view kSecond = "incoming/fedcba9876543210.part";

class IncomingStore {
public:
    IncomingStore()
        : m_scratch("incoming-folder"), m_disk(m_platform, m_scratch.path() / "store"),
          m_folder(m_disk, m_scratch.path() / "store") {
        m_scratch.folder("store");
    }

    IncomingStore& file(std::string_view name, std::string_view text = "mine") {
        m_scratch.file("store/" + std::string(name), text);
        return *this;
    }
    IncomingStore& folder(std::string_view name) {
        m_scratch.folder("store/" + std::string(name));
        return *this;
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    const test::StoreClockProxy& clock() const { return m_clock; }
    std::filesystem::path at(std::string_view name) const { return m_folder.root() / name; }

    ArrivalFileCreation create() { return adapter().create(); }
    IncomingSweep sweep() { return adapter().sweep(); }

    std::vector<std::filesystem::path> namesOf(StoreCallKind kind) const {
        std::vector<std::filesystem::path> names;
        for (const StoreCall& call : m_disk.calls()) {
            if (call.kind == kind) {
                names.push_back(call.name);
            }
        }
        return names;
    }

    usize waiting() const {
        const std::filesystem::directory_iterator files(at("incoming"));
        return static_cast<usize>(std::ranges::distance(begin(files), end(files)));
    }

    test::FolderSnapshot picture() const {
        return test::FolderSnapshotBuilder::build(m_folder.root());
    }

private:
    IncomingFolderAdapter adapter() {
        return {m_folder, RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain)};
    }

    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
};

usize distinct(std::vector<std::filesystem::path> names) {
    std::ranges::sort(names);
    const auto repeated = std::ranges::unique(names);
    return names.size() - repeated.size();
}

} // namespace

TEST_CASE("an arriving file gets a drawn name in the waiting folder", "[addons][store]") {
    IncomingStore store;
    store.folder("incoming");
    const ArrivalFileCreation first = store.create();
    const ArrivalFileCreation second = store.create();
    CHECK(first.change.isDone());
    REQUIRE(first.file != nullptr);
    CHECK(second.file != nullptr);
    CHECK(first.name != second.name);
    CHECK(std::filesystem::is_regular_file(
        store.at("incoming/" + StoredNameAdapter::textOf(first.name))));
    CHECK(store.waiting() == 2);
}

TEST_CASE("a name that is taken is drawn again, five times at most, and what has it stays",
          "[addons][store]") {
    const usize taken = GENERATE(usize{4}, usize{5});
    CAPTURE(taken);
    IncomingStore store;
    store.file(kFirst);
    for (usize draw = 1; draw <= taken; ++draw) {
        store.disk().refuse({.kind = StoreCallKind::Create, .nth = draw}, kExists);
    }
    const ArrivalFileCreation arrival = store.create();
    CHECK(arrival.change.outcome ==
          (taken == 4 ? FileChangeOutcome::Done : FileChangeOutcome::NameTaken));
    CHECK((arrival.file != nullptr) == (taken == 4));
    CHECK(store.waiting() == (taken == 4 ? 2 : 1));
    CHECK(readTextFile(store.at(kFirst)) == "mine");
    CHECK(distinct(store.namesOf(StoreCallKind::Create)) == 5);
    CHECK(store.disk().calls().size() == 5);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a refused creation is tried again under the same name and ends after eight seconds",
          "[addons][store]") {
    IncomingStore store;
    store.folder("incoming");
    store.disk().refuse({.kind = StoreCallKind::Create}, kDenied, kTriesToTheEnd - 1);
    CHECK(store.create().file != nullptr);
    CHECK(distinct(store.namesOf(StoreCallKind::Create)) == 1);
    CHECK(store.clock().elapsed() == 8s);

    store.disk().refuse({.kind = StoreCallKind::Create}, kDenied, kTriesToTheEnd);
    const ArrivalFileCreation refused = store.create();
    CHECK(refused.file == nullptr);
    CHECK(refused.change == FileChange{.outcome = FileChangeOutcome::Refused, .refusal = kDenied});
}

TEST_CASE("without the waiting folder nothing is made", "[addons][store]") {
    IncomingStore store;
    const ArrivalFileCreation arrival = store.create();
    CHECK(arrival.file == nullptr);
    CHECK(arrival.change.outcome == FileChangeOutcome::Refused);
    CHECK(arrival.change.refusal.value_or(SystemRefusal{}).meaning() == RefusalMeaning::Gone);
    CHECK(store.disk().calls().size() == 1);
    CHECK(store.sweep() == IncomingSweep{});
    CHECK(store.picture().entries.empty());
}

TEST_CASE("the sweep deletes the files of the grammar and leaves every other name alone",
          "[addons][store]") {
    IncomingStore store;
    store.scratch().file("outside/marker", "mine");
    store.file("incoming/notes.txt")
        .file("incoming/ABCDEF0123456789.part")
        .file("incoming/0123456789abcde.part")
        .file("incoming/0123456789abcdef0.part")
        .file("incoming/0123456789abcdeg.part")
        .file("incoming/0123456789abcdef.part.new")
        .file("incoming/0123456789abcdef.gwad")
        .file("incoming/0123456789abcdef")
        .file("incoming/1111111111111111.part/2222222222222222.part")
        .file("packages/lantern-0123456789abcdef.gwad")
        .file("packages/3333333333333333.part")
        .file("received/4444444444444444.part")
        .file("5555555555555555.part")
        .file("index.json");
    REQUIRE(store.scratch().linkedFolder("store/incoming/6666666666666666.part",
                                         store.scratch().path() / "outside"));
    const test::FolderSnapshot foreign = store.picture();
    store.file(kFirst, "half a package").file(kSecond, "");

    CHECK(store.sweep() == IncomingSweep{.deleted = 2});
    CHECK(store.picture() == foreign);
    CHECK(readTextFile(store.scratch().path() / "outside" / "marker") == "mine");
    CHECK(store.namesOf(StoreCallKind::Remove) ==
          std::vector<std::filesystem::path>{kFirst, kSecond});
    CHECK(store.sweep() == IncomingSweep{});
}

TEST_CASE("a file in the waiting folder that is no plain file of this device is not deleted",
          "[addons][store]") {
    const FilePresence presence = GENERATE(FilePresence::NotLocal, FilePresence::Link,
                                           FilePresence::Other, FilePresence::Unreadable);
    CAPTURE(presence);
    IncomingStore store;
    store.file(kFirst);
    store.disk().answerLook(kFirst, {.presence = presence, .length = 0, .refusal = std::nullopt});
    CHECK(store.sweep() == IncomingSweep{});
    CHECK(readTextFile(store.at(kFirst)) == "mine");
}

TEST_CASE("nothing is deleted through a link in the place of the waiting folder",
          "[addons][store]") {
    IncomingStore store;
    store.scratch().file("outside/0123456789abcdef.part", "mine");
    REQUIRE(store.scratch().linkedFolder("store/incoming", store.scratch().path() / "outside"));
    CHECK(store.sweep() == IncomingSweep{});
    CHECK(readTextFile(store.scratch().path() / "outside/0123456789abcdef.part") == "mine");
    CHECK(store.namesOf(StoreCallKind::Remove).empty());
}

TEST_CASE("a file that is held is waited for and else left, and the sweep goes on",
          "[addons][store]") {
    IncomingStore store;
    store.file(kFirst).file(kSecond);
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    CHECK(store.sweep() == IncomingSweep{.deleted = 1, .left = 1, .refusal = kDenied});
    CHECK(std::filesystem::exists(store.at(kFirst)));
    CHECK_FALSE(std::filesystem::exists(store.at(kSecond)));

    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd - 1);
    CHECK(store.sweep() == IncomingSweep{.deleted = 1});
    CHECK_FALSE(std::filesystem::exists(store.at(kFirst)));
}

TEST_CASE("a file that went by itself is neither deleted nor left", "[addons][store]") {
    IncomingStore store;
    store.file(kFirst);
    store.disk().refuseWhile({.kind = StoreCallKind::Remove}, kGone, [&] {
        std::filesystem::remove(store.at(kFirst));
        return false;
    });
    CHECK(store.sweep() == IncomingSweep{});
}

TEST_CASE("a waiting folder that cannot be read is told and nothing is deleted",
          "[addons][store]") {
    IncomingStore store;
    store.file(kFirst);
    store.disk().refuse({.kind = StoreCallKind::List}, kFull);
    CHECK(store.sweep() == IncomingSweep{.refusal = kFull});
    CHECK(std::filesystem::exists(store.at(kFirst)));
}
