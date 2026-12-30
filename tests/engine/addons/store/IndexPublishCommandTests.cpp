#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexPublishCommand.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::FolderSnapshotBuilder;
using test::ListAfterwards;
using test::PlannedCall;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StepReport;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreStage;
using test::StoreStepIterator;

namespace {

constexpr VersionNumbers kGame{1, 2, 0};

const std::vector<test::StepComplaint> kNoComplaints;

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

StoreIndexMemento listIn(const std::string& text) {
    const IndexReading reading = StoreIndexReadBuilder::build(text, kGame, StoreLimits::kLatestDay);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.dropped == 0);
    return reading.index;
}

StoreIndexMemento listOf(const std::vector<SampleEntry>& entries) {
    return listIn(StoreFolderBuilder::indexText(entries));
}

StoreIndexMemento walkSwitched(bool enabled) {
    SampleEntry entry(walk());
    entry.enabled = enabled;
    return listOf({entry});
}

std::string textOf(const StoreIndexMemento& index) {
    return StoreIndexTextBuilder::build(index).value();
}

StoreIndexMemento listOfLength(usize bytes) {
    StoreIndexMemento index = walkSwitched(true);
    index.carried.push_back({.key = "later", .json = "\"\""});
    index.carried.back().json.insert(1, bytes - textOf(index).size(), 'x');
    return index;
}

class IndexStore {
public:
    IndexStore()
        : m_scratch("index-publish"), m_disk(m_platform, m_scratch.path() / "store"),
          m_folder(m_disk, m_scratch.path() / "store"), m_published(walkSwitched(false)) {
        StoreFolderBuilder(m_folder.root()).installed(walk()).file("notes.txt", "mine").build();
        m_lock = StoreLockProxy::take(m_folder, m_clock, {}).lock;
        REQUIRE(m_lock != nullptr);
    }

    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }
    const StoreIndexMemento& published() const { return m_published; }
    test::FolderSnapshot picture() const { return FolderSnapshotBuilder::build(m_folder.root()); }
    std::string indexText() const { return readTextFile(m_folder.root() / "index.json"); }

    std::optional<PublishRefusal> publish(StoreIndexMemento wanted) {
        const RefusalRetryStrategy retries(m_clock, RefusalPatience::TriesAgain);
        return IndexPublishCommand(m_folder, retries, *m_lock, kGame)
            .execute(std::move(wanted), m_published);
    }

    std::vector<StoreCallKind> kindsAfterTheLock() const {
        std::vector<StoreCallKind> kinds;
        for (const StoreCall& call : m_disk.calls()) {
            kinds.push_back(call.kind);
        }
        kinds.erase(kinds.begin());
        return kinds;
    }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
    std::unique_ptr<const HeldStoreLock> m_lock;
    StoreIndexMemento m_published;
};

void checkNothingIsWritten(const StoreIndexMemento& wanted, const PublishRefusal& expected) {
    IndexStore store;
    const test::FolderSnapshot before = store.picture();
    const PublishRefusal refusal = store.publish(wanted).value_or(PublishRefusal{});
    CHECK(AddonCodeFlyweight::row(refusal.code).spelling ==
          AddonCodeFlyweight::row(expected.code).spelling);
    CHECK(refusal.step == expected.step);
    CHECK(refusal == expected);
    CHECK(store.picture() == before);
    CHECK(store.published() == walkSwitched(false));
    CHECK(store.kindsAfterTheLock().empty());
}

StoreActEnd switchOn(const StoreStage& stage) {
    const StoreFolderFacade folder(stage.fileSystem, stage.root);
    const std::filesystem::path index = stage.root / "index.json";
    StoreIndexMemento published;
    if (std::filesystem::exists(index)) {
        published = listIn(readTextFile(index));
    }
    const StoreLockTaking taking = StoreLockProxy::take(folder, stage.clock, {});
    if (taking.lock == nullptr) {
        return {.succeeds = false,
                .code = std::string(AddonCodeFlyweight::row(taking.code.value()).spelling)};
    }
    const RefusalRetryStrategy retries(stage.clock, RefusalPatience::TriesAgain);
    const std::optional<PublishRefusal> refusal =
        IndexPublishCommand(folder, retries, *taking.lock, kGame)
            .execute(walkSwitched(true), published);
    StoreActEnd end{.succeeds = !refusal.has_value(), .code = ""};
    if (refusal) {
        end.code = AddonCodeFlyweight::row(refusal->code).spelling;
    }
    if (std::filesystem::exists(index)) {
        end.indexInMemory = textOf(published);
    }
    return end;
}

std::vector<PlannedCall> publishCalls() {
    std::vector<PlannedCall> calls{
        {.kind = StoreCallKind::TakeLock,
         .names = "lock",
         .refused = {.code = "store.busy"},
         .tries = StoreLimits::kLockTries},
        {.kind = StoreCallKind::CompareLock,
         .names = "lock",
         .refused = {.code = "store.lock-moved"}},
        {.kind = StoreCallKind::List, .names = "."},
        {.kind = StoreCallKind::Create, .names = "index.json.new"},
        {.kind = StoreCallKind::Write, .names = "index.json.new"},
        {.kind = StoreCallKind::Flush, .names = "index.json.new"},
        {.kind = StoreCallKind::Close, .names = "index.json.new"},
        {.kind = StoreCallKind::Replace,
         .names = "index.json.new > index.json",
         .afterStop = ListAfterwards::AsAfter},
        {.kind = StoreCallKind::FlushFolder,
         .names = ".",
         .afterStop = ListAfterwards::AsAfter,
         .refused = {
             .code = "", .succeeds = true, .endsTheAct = false, .list = ListAfterwards::AsAfter}}};
    return calls;
}

StoreActPlan switchPlan(test::StoreLayout layout, std::optional<PlannedCall> fourth) {
    StoreActPlan plan;
    plan.lay = std::move(layout);
    plan.act = switchOn;
    plan.calls = publishCalls();
    if (fourth) {
        plan.calls.insert(plan.calls.begin() + 3, *fourth);
    }
    plan.wish.switchedOn = {walk().fileName()};
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

} // namespace

TEST_CASE("a stop at any step of a publish leaves the old list or the new one", "[addons][store]") {
    const StepReport report = StoreStepIterator::iterate(switchPlan(
        [](const std::filesystem::path& root) {
            StoreFolderBuilder(root).installed(walk()).file("notes.txt", "mine").build();
        },
        std::nullopt));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 31);
}

TEST_CASE("a pending list that was left behind is removed first, whatever it holds",
          "[addons][store]") {
    const std::string left =
        GENERATE(as<std::string>(), "half a li", StoreFolderBuilder::indexText({}), "");
    CAPTURE(left);
    const StepReport report = StoreStepIterator::iterate(switchPlan(
        [&](const std::filesystem::path& root) {
            StoreFolderBuilder(root).installed(walk()).file("index.json.new", left).build();
        },
        PlannedCall{.kind = StoreCallKind::Remove, .names = "index.json.new"}));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 35);
}

TEST_CASE("a stop at any step of the first publish leaves no list or a whole one",
          "[addons][store]") {
    const StepReport report = StoreStepIterator::iterate(switchPlan(
        [](const std::filesystem::path& root) {
            StoreFolderBuilder(root).package("packages", walk()).withoutIndex().build();
        },
        PlannedCall{.kind = StoreCallKind::Look, .names = "index.json"}));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 34);
}

TEST_CASE("a published list is the one in memory, and a refused one is forgotten",
          "[addons][store]") {
    IndexStore store;
    store.disk().flushForReal();
    CHECK(store.publish(walkSwitched(true)) == std::nullopt);
    CHECK(store.published() == walkSwitched(true));
    CHECK(store.indexText() == textOf(walkSwitched(true)));

    store.disk().refuse({.kind = StoreCallKind::Replace}, test::kPassingRefusal, 41);
    CHECK(store.publish(listOf({})) == PublishRefusal{.code = AddonCode::StoreUnwritable,
                                                      .step = PublishStep::Replace,
                                                      .refusal = test::kPassingRefusal});
    CHECK(store.published() == walkSwitched(true));
    CHECK(store.indexText() == textOf(walkSwitched(true)));
    CHECK(store.clock().elapsed() == 8s);

    store.disk().refuse({.kind = StoreCallKind::Replace}, test::kPassingRefusal, 40);
    CHECK(store.publish(listOf({})) == std::nullopt);
    CHECK(store.published() == listOf({}));
    CHECK(store.indexText() == textOf(listOf({})));
}

TEST_CASE("a list is published on a real disk with real flushes", "[addons][store]") {
    const test::HostileFolderBuilder scratch("index-publish");
    const std::filesystem::path root = scratch.path() / "store";
    StoreFolderBuilder(root).installed(walk()).build();
    PlatformStoreFileSystemAdapter disk;
    test::StoreClockProxy clock;
    const StoreActEnd end = switchOn({.fileSystem = disk, .clock = clock, .root = root});
    CHECK(end.succeeds);
    CHECK(readTextFile(root / "index.json") == textOf(walkSwitched(true)));
    CHECK_FALSE(std::filesystem::exists(root / "index.json.new"));
}

TEST_CASE("a list longer than the most bytes is not written, and one of that length is",
          "[addons][store]") {
    checkNothingIsWritten(listOfLength(StoreLimits::kMostIndexBytes + 1),
                          {.code = AddonCode::StoreFull,
                           .step = PublishStep::BuildText,
                           .textBytes = StoreLimits::kMostIndexBytes + 1});
    IndexStore store;
    CHECK(store.publish(listOfLength(StoreLimits::kMostIndexBytes)) == std::nullopt);
    CHECK(store.indexText().size() == StoreLimits::kMostIndexBytes);
}

TEST_CASE("a list that would not be read back as it is meant is not written", "[addons][store]") {
    const auto checkRefusedAt = [](PublishStep step, const StoreIndexMemento& wanted) {
        checkNothingIsWritten(wanted, {.code = AddonCode::StoreUnpublishable, .step = step});
    };
    StoreIndexMemento pastItsBound = walkSwitched(true);
    pastItsBound.entries.front().usedDay = StoreLimits::kLatestDay + 1;
    checkRefusedAt(PublishStep::BuildText, pastItsBound);

    StoreIndexMemento ofALaterGame = walkSwitched(true);
    ofALaterGame.minGame = {1, 2, 1};
    checkRefusedAt(PublishStep::ReadBack, ofALaterGame);

    StoreIndexMemento tooDeep = walkSwitched(true);
    tooDeep.carried.push_back({.key = "later",
                               .json = std::string(StoreLimits::kDeepestIndexJson, '[') +
                                       std::string(StoreLimits::kDeepestIndexJson, ']')});
    checkRefusedAt(PublishStep::ReadBack, tooDeep);

    StoreIndexMemento withADroppedEntry = walkSwitched(true);
    withADroppedEntry.entries.front().carried.push_back(
        {.key = "later", .json = R"({"key":1,"key":2})"});
    checkRefusedAt(PublishStep::ReadBack, withADroppedEntry);

    StoreIndexMemento readInAnotherSpelling = walkSwitched(true);
    readInAnotherSpelling.carried.push_back({.key = "later", .json = "1e15"});
    checkRefusedAt(PublishStep::ReadBack, readInAnotherSpelling);
}

TEST_CASE("a day that lies ahead of the clock does not hold a list back", "[addons][store]") {
    IndexStore store;
    StoreIndexMemento ahead = walkSwitched(true);
    ahead.entries.front().addedDay = StoreLimits::kLatestDay;
    ahead.entries.front().usedDay = StoreLimits::kLatestDay;
    CHECK(store.publish(ahead) == std::nullopt);
    CHECK(store.published() == ahead);
}

TEST_CASE("a store whose lock file was replaced is not written again", "[addons][store]") {
    IndexStore store;
    const test::FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::CompareLock}, test::kPassingRefusal);
    const PublishRefusal moved{.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock};
    CHECK(store.publish(walkSwitched(true)) == moved);
    CHECK(store.publish(walkSwitched(true)) == moved);
    CHECK(store.kindsAfterTheLock() == std::vector{StoreCallKind::CompareLock});
    CHECK(store.picture() == before);
    CHECK(store.published() == walkSwitched(false));
}
