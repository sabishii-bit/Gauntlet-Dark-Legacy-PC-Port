#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/WalkDefinitionBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/SessionStoreFixture.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using test::SampleTextFlyweight;

namespace {

constexpr usize kMebibyte = 1'048'576;
constexpr usize kFirstNumber = 100;
constexpr u16 kRevisionOfThisGame{PackageLimits::kIntakeRevision};
constexpr u16 kEarlierRevision = kRevisionOfThisGame - 1;
constexpr std::array<std::string_view, 3> kDepthWords{"Manifest", "Definitions", "Full"};

struct PackageCollection {
    usize packages = 0;
    usize listsInEach = 0;
    usize listBytes = kMebibyte;

    usize packageBytes() const { return listsInEach * listBytes; }
    usize bytes() const { return packages * packageBytes(); }
};

struct TimedStart {
    std::chrono::duration<f64> elapsed{};
    usize mounted = 0;
    std::vector<IntakeDepth> depths;
};

std::vector<u8> walkOfLists(usize number, usize lists, std::string_view list,
                            std::string_view lastList) {
    constexpr std::string_view kEntry =
        R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
    std::string entries;
    for (usize place = 0; place < lists; ++place) {
        const std::string name = std::format("w{}", kFirstNumber + place);
        entries += place == 0 ? "" : ",";
        entries += SampleTextFlyweight::changed(
            SampleTextFlyweight::changed(kEntry, "walkers", name), "stages", name);
    }
    const std::string manifest = SampleTextFlyweight::changed(
        SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, kEntry, entries), "evening-walk",
        std::format("walk{}", kFirstNumber + number));
    test::HostilePackageBuilder package;
    package.part(SampleTextFlyweight::kManifestName, manifest);
    for (usize place = 0; place < lists; ++place) {
        package.part(std::format("shared/w{}.json", kFirstNumber + place),
                     place + 1 == lists ? lastList : list);
    }
    return package.build().bytes;
}

class TimedStartFacade {
public:
    explicit TimedStartFacade(const PackageCollection& collection) {
        test::StoreFolderBuilder(root()).build();
        m_scratch.folder("home");
        const usize lists = collection.listsInEach;
        const usize bytesAroundTheLists = walkOfLists(0, lists, "", "").size();
        const std::string list = test::WalkDefinitionBuilder::ofBytes(collection.listBytes);
        const std::string lastList =
            test::WalkDefinitionBuilder::ofBytes(collection.listBytes - bytesAroundTheLists);
        for (usize number = 0; number < collection.packages; ++number) {
            install(walkOfLists(number, lists, list, lastList));
        }
    }

    TimedStart start(IntakeDepth depth) {
        for (StoreEntry& entry : m_list.entries) {
            entry.intakeRevision =
                depth == IntakeDepth::Full ? kEarlierRevision : kRevisionOfThisGame;
        }
        m_scratch.file("store/index.json", listAsInstalled());

        TimedStart timed;
        AddonSessionFacade session;
        const std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
        session.open(requestNoting(timed.depths));
        const std::shared_ptr<const MountedAddonList> list =
            test::session::listInMode(session, StoreMode::Writer);
        timed.elapsed = std::chrono::steady_clock::now() - begin;
        timed.mounted = static_cast<usize>(
            std::ranges::count(list->rows, AddonRowState::Mounted, &AddonRow::state));
        session.close();
        return timed;
    }

    std::string listAsInstalled() const { return StoreIndexTextBuilder::build(m_list).value(); }
    std::string listOnTheDisk() const { return readTextFile(root() / "index.json"); }
    std::vector<u64> bytesOfEachFile() const {
        std::vector<u64> bytes;
        for (const auto& file : std::filesystem::directory_iterator(root() / "packages")) {
            bytes.push_back(file.file_size());
        }
        return bytes;
    }

private:
    std::filesystem::path root() const { return m_scratch.path() / "store"; }

    void install(const std::vector<u8>& image) {
        game::GameIntakeFacade game("1.2.0");
        const IntakeTables tables = game.tables();
        PackageMemoryAdapter source(image);
        const IntakeResult result = PackageIntakeFacade::read(
            {.source = source, .depth = IntakeDepth::Manifest, .tables = tables});
        REQUIRE(result.accepted.has_value());
        const StoredLabels labels =
            game::StoredLabelsBuilder::build(*result.accepted, tables.manifest.kinds);
        StoreEntry entry = StoreEntryBuilder::buildInstalled({.package = *result.accepted,
                                                              .labels = labels,
                                                              .fileBytes = image.size(),
                                                              .today = test::kSampleDay})
                               .value();
        entry.enabled = true;
        writeFile(
            root() / "packages" /
                StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id)),
            image);
        m_list.entries.push_back(std::move(entry));
    }

    AddonSessionRequest requestNoting(std::vector<IntakeDepth>& depths) {
        return {.means = {.fileSystem = m_disk,
                          .clock = m_clock,
                          .game = test::recovered::kGame,
                          .judge =
                              [&depths, judge = game::StoredLabelsBuilder::judgeOf("1.2.0")](
                                  PackageSource& source, IntakeDepth depth, const PackageId& id) {
                                  depths.push_back(depth);
                                  return judge(source, depth, id);
                              }},
                .installation = test::opened::installationBeside(root()),
                .named = root()};
    }

    test::HostileFolderBuilder m_scratch{"store-timed-start"};
    PlatformStoreFileSystemAdapter m_disk;
    SystemClockAdapter m_clock;
    StoreIndexMemento m_list;
};

void skipWithoutSpaceFor(const PackageCollection& collection) {
    const u64 needed = collection.bytes() + StoreLimits::kSpareBytes;
    const u64 available = std::filesystem::space(test::scratchRoot()).available;
    if (available < needed) {
        SKIP("the folder for temporary files has " << available / kMebibyte << " MiB free, and "
                                                   << needed / kMebibyte << " MiB are needed");
    }
}

void checkAndPrint(const PackageCollection& collection, const TimedStart& timed,
                   IntakeDepth depth) {
    CHECK(timed.mounted == collection.packages);
    CHECK(timed.depths == std::vector<IntakeDepth>(collection.packages, depth));
    const f64 mebibytes = static_cast<f64>(collection.bytes()) / static_cast<f64>(kMebibyte);
    WARN(std::format("{} bytes ({:.0f} MiB), packages: {}, depth: {}, {:.3f} s, {:.0f} MiB a "
                     "second; not a cold read, which needs a restart after the files are written",
                     collection.bytes(), mebibytes, collection.packages,
                     kDepthWords.at(std::to_underlying(depth)), timed.elapsed.count(),
                     mebibytes / timed.elapsed.count()));
}

} // namespace

TEST_CASE("the packages of a timed start have the bytes that are told, and are read as deep",
          "[addons][store]") {
    const PackageCollection collection{.packages = 2, .listsInEach = 3, .listBytes = 16'384};
    TimedStartFacade store(collection);
    const IntakeDepth depth = GENERATE(IntakeDepth::Manifest, IntakeDepth::Full);
    CAPTURE(kDepthWords.at(std::to_underlying(depth)));
    const TimedStart timed = store.start(depth);
    CHECK(timed.mounted == 2);
    CHECK(timed.depths == std::vector<IntakeDepth>(2, depth));
    CHECK(store.bytesOfEachFile() == std::vector<u64>(2, collection.packageBytes()));
    CHECK((store.listOnTheDisk() == store.listAsInstalled()) == (depth == IntakeDepth::Manifest));
}

TEST_CASE("the start of a game with many add-ons is timed", "[.store-mount-benchmark]") {
    const PackageCollection collection =
        GENERATE(PackageCollection{.packages = 5, .listsInEach = 6},
                 PackageCollection{.packages = 15, .listsInEach = 10},
                 PackageCollection{.packages = 40, .listsInEach = 15});
    skipWithoutSpaceFor(collection);
    TimedStartFacade store(collection);
    for (usize start = 0; start < 2; ++start) {
        checkAndPrint(collection, store.start(IntakeDepth::Manifest), IntakeDepth::Manifest);
    }
}

TEST_CASE("the first start after a change of the reader is timed", "[.store-mount-benchmark]") {
    const PackageCollection collection{.packages = 1, .listsInEach = 16};
    skipWithoutSpaceFor(collection);
    TimedStartFacade store(collection);
    checkAndPrint(collection, store.start(IntakeDepth::Full), IntakeDepth::Full);
}
