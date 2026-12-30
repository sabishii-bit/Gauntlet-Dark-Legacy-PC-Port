#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Names = std::vector<std::string>;

constexpr std::string_view kMaze = "maze-0123456789abcdef.gwad";
constexpr std::string_view kWalk = "walk-00000000000000ff.gwad";
constexpr SystemRefusal kRefusal{.number = 5};

FileLook lookWith(FilePresence presence, u64 length = 0) {
    return {.presence = presence, .length = length, .refusal = std::nullopt};
}

class ListedStore {
public:
    explicit ListedStore(std::string_view name)
        : m_scratch(name), m_disk(m_platform, m_scratch.path()) {}

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }

    StoreFolderListing list() {
        const test::FolderSnapshot before = test::FolderSnapshotBuilder::build(m_scratch.path());
        const StoreFolderListing listing =
            StoreFolderIterator::list(StoreFolderFacade(m_disk, m_scratch.path()));
        CHECK(std::ranges::all_of(m_disk.calls(), [](const StoreCall& call) {
            return call.kind == StoreCallKind::List;
        }));
        CHECK(m_disk.calls().size() == 2);
        CHECK(test::FolderSnapshotBuilder::build(m_scratch.path()) == before);
        return listing;
    }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
};

Names namesIn(const PackageFolderListing& listing) {
    Names names;
    for (const StoredFile& file : listing.packages) {
        CHECK(StoredNameAdapter::textOf(file.name) == file.fileName);
        names.push_back(file.fileName);
    }
    return names;
}

std::string pathOf(std::string_view folder, std::string_view name) {
    return std::string(folder) + "/" + std::string(name);
}

} // namespace

TEST_CASE("the files of each folder are told by their names, and no file is opened",
          "[addons][store]") {
    ListedStore store("listing-both");
    store.scratch()
        .file(pathOf("packages", kMaze), "maze")
        .file(pathOf("received", kWalk), "walks")
        .file(pathOf("received", kMaze));

    const StoreFolderListing listing = store.list();

    CHECK(listing.packages.isComplete());
    CHECK(listing.received.isComplete());
    CHECK(namesIn(listing.packages) == Names{std::string(kMaze)});
    CHECK(namesIn(listing.received) == Names{std::string(kMaze), std::string(kWalk)});
    REQUIRE(listing.received.packageNamed(kWalk) != nullptr);
    CHECK(listing.received.packageNamed(kWalk)->look == lookWith(FilePresence::File, 5));
    CHECK(listing.packages.packageNamed(kWalk) == nullptr);
    CHECK(listing.packages.strangers + listing.received.strangers == 0);
}

TEST_CASE("a file or link of another name is a stranger in its folder, and nothing else is counted",
          "[addons][store]") {
    ListedStore store("listing-strangers");
    store.scratch()
        .file("packages/letter.txt")
        .file("packages/maze.gwad")
        .file("packages/pipe")
        .file("packages/maze-0123456789abcdef.gwad.part")
        .folder("packages/a-folder")
        .file("packages/a-folder/inner.txt")
        .file("received/0123456789abcdef.part")
        .file("a-stranger.txt")
        .file("incoming/letter.txt")
        .file(pathOf("incoming", kMaze));
    REQUIRE(store.scratch().linkedFolder("received/a-link", store.scratch().path() / "nowhere"));
    store.disk()
        .answerLook("packages/letter.txt", lookWith(FilePresence::NotLocal))
        .answerLook("packages/pipe", lookWith(FilePresence::Other));

    const StoreFolderListing listing = store.list();

    CHECK(listing.packages.strangers == 3);
    CHECK(listing.received.strangers == 2);
    CHECK(namesIn(listing.packages).empty());
    CHECK(namesIn(listing.received).empty());
    CHECK(listing.packages.inAnotherCase.empty());
}

TEST_CASE("a name that differs from a package's only in case is a stranger that is remembered",
          "[addons][store]") {
    ListedStore store("listing-case");
    store.scratch()
        .file("packages/Maze-0123456789abcdef.gwad")
        .file("received/WALK-00000000000000FF.GWAD")
        .file("received/LETTER.TXT");

    const StoreFolderListing listing = store.list();

    CHECK(namesIn(listing.packages).empty());
    CHECK(listing.packages.inAnotherCase == Names{std::string(kMaze)});
    CHECK(listing.received.inAnotherCase == Names{std::string(kWalk)});
    CHECK(listing.packages.strangers == 1);
    CHECK(listing.received.strangers == 2);
}

TEST_CASE("a folder that is absent is lost, and one that is refused is neither lost nor listed",
          "[addons][store]") {
    ListedStore store("listing-folders");
    const std::string folder = GENERATE("packages", "received");
    CAPTURE(folder);
    const bool isPackages = folder == "packages";
    store.scratch().folder(isPackages ? "received" : "packages");

    SECTION("absent") {
        const StoreFolderListing listing = store.list();
        const PackageFolderListing& asked = isPackages ? listing.packages : listing.received;
        const PackageFolderListing& other = isPackages ? listing.received : listing.packages;
        CHECK(asked.isLost());
        CHECK_FALSE(asked.isComplete());
        CHECK(other.isComplete());
        CHECK_FALSE(other.isLost());
    }
    SECTION("refused") {
        store.scratch().file(pathOf(folder, kMaze));
        store.disk().refuse({.kind = StoreCallKind::List, .name = folder}, kRefusal);
        const StoreFolderListing listing = store.list();
        const PackageFolderListing& asked = isPackages ? listing.packages : listing.received;
        CHECK_FALSE(asked.isLost());
        CHECK_FALSE(asked.isComplete());
        CHECK(asked.folder.refusal == kRefusal);
        CHECK(namesIn(asked).empty());
    }
}

TEST_CASE("a store whose own folder is gone has lost both of its folders", "[addons][store]") {
    const test::HostileFolderBuilder scratch("listing-no-root");
    PlatformStoreFileSystemAdapter platform;
    const StoreFolderListing listing =
        StoreFolderIterator::list(StoreFolderFacade(platform, scratch.path() / "gone"));
    CHECK(listing.packages.isLost());
    CHECK(listing.received.isLost());
}

TEST_CASE("a file that goes while its folder is listed is no longer there", "[addons][store]") {
    ListedStore store("listing-gone-file");
    store.scratch()
        .file(pathOf("packages", kMaze))
        .file(pathOf("packages", kWalk))
        .file("packages/WALK-0000000000000000.gwad")
        .folder("received");
    store.disk()
        .answerLook(pathOf("packages", kMaze), lookWith(FilePresence::Absent))
        .answerLook("packages/WALK-0000000000000000.gwad", lookWith(FilePresence::Absent));

    const StoreFolderListing listing = store.list();

    CHECK(listing.packages.isComplete());
    CHECK(namesIn(listing.packages) == Names{std::string(kWalk)});
    CHECK(listing.packages.strangers == 0);
    CHECK(listing.packages.inAnotherCase.empty());
}

TEST_CASE("a folder that goes while it is listed is lost with every name in it",
          "[addons][store]") {
    ListedStore store("listing-gone-folder");
    store.scratch()
        .file(pathOf("packages", kMaze))
        .file(pathOf("packages", kWalk))
        .file("packages/letter.txt")
        .folder("received");
    store.disk().answerLook(pathOf("packages", kWalk), lookWith(FilePresence::FolderAbsent));

    const StoreFolderListing listing = store.list();

    CHECK(listing.packages.isLost());
    CHECK(namesIn(listing.packages).empty());
    CHECK(listing.packages.strangers == 0);
}
