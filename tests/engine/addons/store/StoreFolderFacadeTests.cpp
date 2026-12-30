#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

using namespace gdl;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

template <typename Place>
concept NamesAFile = requires(const StoreFolderFacade& store, const Place& place) {
    store.look(place);
    store.create(place);
    store.open(place);
    store.remove(place);
    store.replace(place, IndexFile::Current);
    store.replace(IndexFile::Current, place);
    store.moveToFreeName(place, IndexFile::Current);
    store.moveToFreeName(IndexFile::Current, place);
};

template <typename Place>
concept MayBeActedOn =
    requires(const StoreFolderFacade& store, const Place& place) { store.remove(place); } ||
    requires(const StoreFolderFacade& store, const Place& place) { store.create(place); } ||
    requires(const StoreFolderFacade& store, const Place& place) { store.open(place); } ||
    requires(const StoreFolderFacade& store, const Place& place) {
        store.replace(IndexFile::Current, place);
    } || requires(const StoreFolderFacade& store, const Place& place) {
        store.replace(place, IndexFile::Current);
    } || requires(const StoreFolderFacade& store, const Place& place) {
        store.moveToFreeName(IndexFile::Current, place);
    } || requires(const StoreFolderFacade& store, const Place& place) {
        store.moveToFreeName(place, IndexFile::Current);
    };

template <typename Place>
concept IsAFolder =
    requires(const StoreFolderFacade& store, const Place& place) { store.makeFolder(place); } ||
    requires(const StoreFolderFacade& store, const Place& place) { store.list(place); } ||
    requires(const StoreFolderFacade& store, const Place& place) { store.flushFolder(place); };

template <typename Place>
constexpr bool kIsOutsideTheGrammar =
    !MayBeActedOn<Place> && !IsAFolder<Place> &&
    !requires(const StoreFolderFacade& store, const Place& place) { store.look(place); };

StoredPackageName maze() {
    return {.addon = StoredAddonId::fromText("maze").value(),
            .firstOfId = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF}};
}

constexpr ArrivalName kArrival{.drawn = {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10}};
constexpr std::string_view kArrivalText = "incoming/fedcba9876543210.part";

class CalledStore {
public:
    explicit CalledStore(std::string_view name)
        : m_scratch(name), m_root(m_scratch.path() / "addons"), m_disk(m_platform, m_root),
          m_store(m_disk, m_root) {}

    const std::filesystem::path& root() const { return m_root; }
    const StoreFolderFacade& store() const { return m_store; }
    const std::vector<StoreCall>& calls() const { return m_disk.calls(); }

    bool lastCallWas(StoreCallKind kind, const std::filesystem::path& name,
                     const std::optional<std::filesystem::path>& target = std::nullopt) const {
        const StoreCall& last = m_disk.calls().back();
        return last.kind == kind && last.name == name && last.target == target;
    }

private:
    test::HostileFolderBuilder m_scratch;
    std::filesystem::path m_root;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_store;
};

} // namespace

TEST_CASE("only a name of the store's grammar can be given to the store's folder",
          "[addons][store]") {
    STATIC_REQUIRE(NamesAFile<IndexFile>);
    STATIC_REQUIRE(NamesAFile<PackagePlace>);
    STATIC_REQUIRE(NamesAFile<ArrivalName>);
    STATIC_REQUIRE(IsAFolder<StoreFolder>);

    STATIC_REQUIRE(kIsOutsideTheGrammar<std::string>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<std::string_view>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<const char*>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<std::filesystem::path>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<StoredAddonId>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<int>);
}

TEST_CASE("the lock file, a folder and a package without its folder are no files that an act names",
          "[addons][store]") {
    STATIC_REQUIRE(kIsOutsideTheGrammar<StoreRootFile>);
    STATIC_REQUIRE(kIsOutsideTheGrammar<StoredPackageName>);
    STATIC_REQUIRE_FALSE(MayBeActedOn<StoreFolder>);
}

TEST_CASE("each file of the store is found at its place below the root", "[addons][store]") {
    const CalledStore called("facade-places");
    const StoreFolderFacade& store = called.store();
    CHECK(store.root() == called.root());

    const std::array<std::pair<StoreFilePlace, std::string_view>, 8> places{{
        {IndexFile::Current, "index.json"},
        {IndexFile::Pending, "index.json.new"},
        {IndexFile::Earlier, "index.json.previous"},
        {IndexFile::PendingEarlier, "index.json.previous.new"},
        {IndexFile::Damaged, "index.json.damaged"},
        {PackagePlace{.folder = PackageFolder::Packages, .name = maze()},
         "packages/maze-0123456789abcdef.gwad"},
        {PackagePlace{.folder = PackageFolder::Received, .name = maze()},
         "received/maze-0123456789abcdef.gwad"},
        {kArrival, kArrivalText},
    }};
    for (const auto& [place, name] : places) {
        CAPTURE(name);
        CHECK(store.look(place).presence == FilePresence::FolderAbsent);
        CHECK(called.lastCallWas(StoreCallKind::Look, name));
        store.create(place);
        CHECK(called.lastCallWas(StoreCallKind::Create, name));
        store.open(place);
        CHECK(called.lastCallWas(StoreCallKind::Open, name));
        store.remove(place);
        CHECK(called.lastCallWas(StoreCallKind::Remove, name));
        store.replace(place, kArrival);
        CHECK(called.lastCallWas(StoreCallKind::Replace, name, kArrivalText));
        store.moveToFreeName(kArrival, place);
        CHECK(called.lastCallWas(StoreCallKind::MoveToFreeName, kArrivalText, name));
    }
}

TEST_CASE("the root and its three folders are made, listed and flushed by what they are",
          "[addons][store]") {
    const CalledStore called("facade-folders");
    const StoreFolderFacade& store = called.store();
    CHECK(store.lookAtRoot().presence == FilePresence::Absent);
    CHECK(called.lastCallWas(StoreCallKind::Look, "."));
    CHECK(store.makeRoot().isDone());
    CHECK(called.lastCallWas(StoreCallKind::MakeFolder, "."));
    CHECK(store.flushFolderAroundRoot().isDone());
    CHECK(called.lastCallWas(StoreCallKind::FlushFolder, called.root().parent_path()));

    const std::array<std::pair<StoreFolder, std::string_view>, 3> folders{
        {{StoreFolder::Packages, "packages"},
         {StoreFolder::Received, "received"},
         {StoreFolder::Incoming, "incoming"}}};
    for (const auto& [folder, name] : folders) {
        CAPTURE(name);
        CHECK(store.makeFolder(folder).isDone());
        CHECK(called.lastCallWas(StoreCallKind::MakeFolder, name));
        CHECK(store.look(folder).presence == FilePresence::Folder);
        CHECK(called.lastCallWas(StoreCallKind::Look, name));
        CHECK(store.list(folder).isComplete());
        CHECK(called.lastCallWas(StoreCallKind::List, name));
        CHECK(store.flushFolder(folder).isDone());
        CHECK(called.lastCallWas(StoreCallKind::FlushFolder, name));
    }
    CHECK(store.flushRoot().isDone());
    CHECK(called.lastCallWas(StoreCallKind::FlushFolder, "."));
    CHECK(store.listRoot().names.size() == folders.size());
    CHECK(called.lastCallWas(StoreCallKind::List, "."));
}

TEST_CASE("the lock and the room on the volume are those of the root", "[addons][store]") {
    const CalledStore called("facade-lock");
    const StoreFolderFacade& store = called.store();
    REQUIRE(store.makeRoot().isDone());

    CHECK_FALSE(store.probeLock().present);
    CHECK(called.lastCallWas(StoreCallKind::ProbeLock, "lock"));
    CHECK(store.tryLock().outcome == FileLockOutcome::Taken);
    CHECK(called.lastCallWas(StoreCallKind::TakeLock, "lock"));
    CHECK(std::filesystem::is_regular_file(called.root() / "lock"));
    CHECK(store.freeBytes().has_value());
    CHECK(called.lastCallWas(StoreCallKind::AskFreeBytes, "."));
}

TEST_CASE("an arriving file gets a drawn name and then the name of its package",
          "[addons][store]") {
    const CalledStore called("facade-arrival");
    const StoreFolderFacade& store = called.store();
    REQUIRE(store.makeRoot().isDone());
    REQUIRE(store.makeFolder(StoreFolder::Incoming).isDone());
    REQUIRE(store.makeFolder(StoreFolder::Packages).isDone());

    const ArrivalName drawn = store.drawArrivalName();
    CHECK(drawn != store.drawArrivalName());
    const StoreFileCreation created = store.create(drawn);
    REQUIRE(created.file != nullptr);
    const std::vector<u8> bytes{1, 2, 3};
    CHECK(created.file->write(bytes).isDone());
    CHECK(created.file->close().isDone());
    const FolderLook incoming = store.list(StoreFolder::Incoming);
    REQUIRE(incoming.names.size() == 1);
    CHECK(StoredNameAdapter::arrivalNameFrom(incoming.names.front().name.string()) == drawn);

    const PackagePlace place{.folder = PackageFolder::Packages, .name = maze()};
    CHECK(store.moveToFreeName(drawn, place).isDone());
    CHECK(readFile(called.root() / "packages" / "maze-0123456789abcdef.gwad") == bytes);
    CHECK(store.remove(place).isDone());
    CHECK(store.list(StoreFolder::Packages).names.empty());
}
