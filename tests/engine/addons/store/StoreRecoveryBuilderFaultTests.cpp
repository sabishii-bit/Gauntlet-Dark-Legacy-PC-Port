#include <filesystem>
#include <format>
#include <functional>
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
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreRecoveryBuilder.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::OpeningStops;
using test::PlannedCall;
using test::PlannedRefusalEnd;
using test::SampleEntry;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreLayout;
using test::StoreStage;

namespace {

const std::vector<test::StepComplaint> kNoComplaints;

StoreActEnd openTheStore(const StoreStage& stage) {
    const StoreFolderFacade folder(stage.fileSystem, stage.root);
    const StoreLockTaking taking = StoreLockProxy::take(folder, stage.clock, {});
    if (taking.lock == nullptr) {
        return {.succeeds = false,
                .code = std::string(AddonCodeFlyweight::row(taking.code.value()).spelling)};
    }
    const IndexLoadChain chain(folder, stage.clock, kGame, RefusalPatience::TriesAgain);
    const IndexLoading loaded = chain.load();
    if (loaded.pending == PendingIndex::IsTheIndex) {
        chain.putPendingInPlace();
    } else if (loaded.pending == PendingIndex::Stale) {
        folder.remove(IndexFile::Pending);
    }
    const StoreRecovery recovery =
        StoreRecoveryBuilder({.folder = folder,
                              .clock = stage.clock,
                              .lock = *taking.lock,
                              .game = kGame,
                              .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
                              .patience = RefusalPatience::TriesAgain})
            .recover(loaded, loaded.reading.index);
    const std::optional<AddonCode> code =
        recovery.refusal ? std::optional(recovery.refusal->code) : recovery.code;
    return {.succeeds = !code.has_value(),
            .code = code ? std::string(AddonCodeFlyweight::row(*code).spelling) : ""};
}

usize listingsOfAProof() {
    RecoveredStoreFixture store("store-recovery-proof");
    store.builder().installed(walk());
    const StoreEntry entry = store.load().reading.index.entries.front();
    store.disk().refuse({.kind = StoreCallKind::List}, test::kPassingRefusal, kTriesToTheEnd);
    const StoredPackageRuleChain proof(
        StoreFolderFacade(store.disk(), store.root()), store.judge().judge,
        RefusalRetryStrategy(store.clock(), RefusalPatience::TriesAgain));
    REQUIRE(proof.prove(entry, IntakeDepth::Definitions).refusal.has_value());
    return store.calls(StoreCallKind::List).size();
}

class PlannedCalls {
public:
    PlannedCalls& endsWith(std::string_view code, const std::vector<PlannedCall>& calls) {
        return add(calls, {.code = std::string(code)});
    }
    PlannedCalls& goesOnAfter(const std::vector<PlannedCall>& calls) {
        return add(calls, {.code = "", .succeeds = true, .endsTheAct = false});
    }
    PlannedCalls& publishes() {
        return endsWith("store.lock-moved", {kCompareLock})
            .endsWith("store.unwritable", {kListRoot})
            .writes("index.json");
    }
    PlannedCalls& keepsTheDamagedList() {
        return endsWith("store.lock-moved", {kCompareLock})
            .goesOnAfter({kListRoot, {.kind = StoreCallKind::Look, .names = "index.json.damaged"}})
            .goesOnAfter(writingOf("index.json.damaged"))
            .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
    }
    PlannedCalls& moves(std::string_view name, const std::vector<PlannedCall>& madeFirst) {
        goesOnAfter({kCompareLock, {.kind = StoreCallKind::Look, .names = "received"}});
        goesOnAfter(madeFirst);
        return goesOnAfter({{.kind = StoreCallKind::MoveToFreeName,
                             .names = std::format("packages/{0} > received/{0}", name)},
                            {.kind = StoreCallKind::FlushFolder, .names = "received"},
                            {.kind = StoreCallKind::FlushFolder, .names = "packages"}});
    }
    const std::vector<PlannedCall>& all() const { return m_calls; }

    static std::vector<PlannedCall> writingOf(std::string_view name) {
        return {
            {.kind = StoreCallKind::Create, .names = "index.json.new"},
            {.kind = StoreCallKind::Write, .names = "index.json.new"},
            {.kind = StoreCallKind::Flush, .names = "index.json.new"},
            {.kind = StoreCallKind::Close, .names = "index.json.new"},
            {.kind = StoreCallKind::Replace, .names = std::format("index.json.new > {}", name)}};
    }
    static std::vector<PlannedCall> hashOf(const std::string& name) {
        return {{.kind = StoreCallKind::Open, .names = name},
                {.kind = StoreCallKind::Read, .names = name, .tries = kTriesToTheEnd},
                {.kind = StoreCallKind::Read, .names = name, .tries = kTriesToTheEnd}};
    }

    static const PlannedCall kCompareLock;
    static const PlannedCall kListRoot;
    static const PlannedCall kListPackages;
    static const PlannedCall kListReceived;

private:
    PlannedCalls& writes(std::string_view name) {
        return endsWith("store.unwritable", writingOf(name))
            .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
    }
    PlannedCalls& add(const std::vector<PlannedCall>& calls, const PlannedRefusalEnd& refused) {
        for (const PlannedCall& call : calls) {
            m_calls.push_back(call);
            m_calls.back().refused = refused;
        }
        return *this;
    }

    std::vector<PlannedCall> m_calls;
};

const PlannedCall PlannedCalls::kCompareLock{.kind = StoreCallKind::CompareLock, .names = "lock"};
const PlannedCall PlannedCalls::kListRoot{.kind = StoreCallKind::List, .names = "."};
const PlannedCall PlannedCalls::kListPackages{.kind = StoreCallKind::List, .names = "packages"};
const PlannedCall PlannedCalls::kListReceived{.kind = StoreCallKind::List, .names = "received"};

std::vector<PlannedCall> readingsOfTheIndex(usize times) {
    std::vector<PlannedCall> calls;
    for (usize time = 0; time < times; ++time) {
        calls.push_back(PlannedCalls::kListRoot);
        calls.push_back({.kind = StoreCallKind::Open, .names = "index.json"});
        calls.push_back(
            {.kind = StoreCallKind::Read, .names = "index.json", .tries = kTriesToTheEnd});
    }
    return calls;
}

PlannedCalls callsOfTheLock() {
    return PlannedCalls().endsWith(
        "store.busy",
        {{.kind = StoreCallKind::TakeLock, .names = "lock", .tries = StoreLimits::kLockTries}});
}

PlannedCalls callsBeforeARebuild() {
    return callsOfTheLock()
        .endsWith("store.index-unreadable", readingsOfTheIndex(6))
        .endsWith("store.incomplete",
                  {PlannedCalls::kListPackages,
                   PlannedCalls::kListReceived,
                   PlannedCalls::kListRoot,
                   {.kind = StoreCallKind::Open, .names = "index.json.previous"},
                   {.kind = StoreCallKind::Read,
                    .names = "index.json.previous",
                    .tries = kTriesToTheEnd}});
}

PlannedCall listingOfTheProof() {
    PlannedCall listing = PlannedCalls::kListPackages;
    listing.tries = listingsOfAProof();
    return listing;
}

StoreActPlan openingPlan(StoreLayout layout, const PlannedCalls& calls) {
    StoreActPlan plan;
    plan.lay = std::move(layout);
    plan.act = openTheStore;
    plan.calls = calls.all();
    plan.open = openTheStore;
    plan.openingStops = OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

using StoreContents = void (*)(StoreFolderBuilder&);

void layADamagedStore(StoreFolderBuilder& store) {
    store.file(kIndex, kHalfAList)
        .file("notes.txt", "mine")
        .earlierEntry(entryOf(walk(), settle))
        .package("packages", walk())
        .package("packages", cave())
        .withoutFolder("received");
}

void layADamagedStoreWithALostFolder(StoreFolderBuilder& store) {
    store.file(kIndex, kHalfAList)
        .file("notes.txt", "mine")
        .earlierEntry(entryOf(walk(), settle))
        .withoutFolder("packages");
}

void layABrokenEntry(StoreFolderBuilder& store) {
    store.entry(entryOf(maze(), breakIt))
        .switchedOn(walk())
        .file("notes.txt", "mine")
        .package("received", walk())
        .package("packages", cave());
}

StoreLayout layOf(StoreContents contents) {
    return [contents](const std::filesystem::path& root) {
        StoreFolderBuilder builder(root);
        contents(builder);
        builder.build();
    };
}

std::string aListThatIsTooLong() {
    std::string blanks(StoreLimits::kMostIndexBytes + 9, ' ');
    return blanks;
}

Names listAfterAnOpening(StoreContents contents) {
    RecoveredStoreFixture store("store-recovery-opened");
    contents(store.builder());
    store.builder().build();
    openTheStore({.fileSystem = store.disk(), .clock = store.clock(), .root = store.root()});
    return store.words();
}

} // namespace

TEST_CASE("a file that cannot be moved keeps its place, and its add-on is unreadable for this run",
          "[addons][store]") {
    const bool isRebuild = GENERATE(false, true);
    RecoveredStoreFixture store;
    store.builder().package("packages", walk());
    if (isRebuild) {
        store.builder().withoutIndex();
    }
    SECTION("the move is refused to the end") {
        store.disk().refuse({.kind = StoreCallKind::MoveToFreeName}, kDenied, kTriesToTheEnd);
    }
    SECTION("the folder of received add-ons cannot be made") {
        store.builder().withoutFolder("received");
        store.disk().refuse({.kind = StoreCallKind::MakeFolder}, kFull);
    }
    SECTION("the folder of received add-ons cannot be looked at") {
        store.disk().refuse({.kind = StoreCallKind::Look, .name = "received"}, kDenied);
    }
    const StoreRecovery recovery = store.recover();
    CHECK(wordsOf(recovery.index) == Names{"walk.0 received adopted package.unreadable"});
    CHECK(store.words() == Names{"walk.0 received adopted"});
    CHECK(store.has(in("packages", walk())));

    CHECK(wordsOf(store.recover().index) == Names{"walk.0 received adopted"});
    CHECK(store.has(in("received", walk())));
    CHECK_FALSE(store.has(in("packages", walk())));
    CHECK(store.isSettled());
}

TEST_CASE("the mark of a refused move goes from the list with the next move", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .entry(entryOf(walk(),
                       [](SampleEntry& entry) {
                           receive(entry);
                           entry.problem = "package.unreadable";
                       }))
        .package("packages", walk());
    CHECK(wordsOf(store.recover().index) == Names{"walk.0 received"});
    CHECK(store.words() == Names{"walk.0 received"});
    CHECK(store.has(in("received", walk())));
}

TEST_CASE("nothing is moved or deleted while the list that says so is not on the disk",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .package("received", walk())
        .entry(entryOf(cave(), breakIt))
        .entry(entryOf(maze(),
                       [](SampleEntry& entry) {
                           receive(entry);
                           switchOn(entry);
                       }))
        .package("packages", maze())
        .package("packages", lamp());
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    AddonCode expected = AddonCode::StoreUnwritable;
    SECTION("the disk is full") {
        store.disk().refuse({.kind = StoreCallKind::Create}, kFull, 2);
    }
    SECTION("the lock file is another one") {
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
        expected = AddonCode::StoreLockMoved;
    }
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    REQUIRE(recovery.refusal.has_value());
    CHECK(recovery.refusal->code == expected);
    CHECK_FALSE(recovery.note.has_value());
    CHECK(wordsOf(recovery.index) == Names{"walk.0 installed on", "maze.0 received"});
    CHECK(store.picture() == before);
}

TEST_CASE("no file is touched under a foreign lock, also when the list needs no writing",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .package("received", walk())
        .entry(entryOf(maze(), receive))
        .package("packages", maze());
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
    store.recover(loaded, loaded.reading.index);
    CHECK(store.picture() == before);
}

TEST_CASE("an adoption that cannot be written leaves the file and ends the taking in",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).package("packages", cave()).package("packages", maze());
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::Create}, kFull);
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    REQUIRE(recovery.refusal.has_value());
    CHECK(recovery.refusal->code == AddonCode::StoreUnwritable);
    CHECK(recovery.adopted == 0);
    CHECK(recovery.index == loaded.reading.index);
    CHECK(store.picture() == before);
}

TEST_CASE("a rebuilt list that cannot be written is told, and the next time finishes the work",
          "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .file(kIndex, kHalfAList)
        .package("packages", walk())
        .package("packages", lamp())
        .earlierEntry(entryOf(walk(), switchOn));
    store.disk().refuse({.kind = StoreCallKind::Create, .nth = 2}, kFull);
    const StoreRecovery recovery = store.recover();
    REQUIRE(recovery.refusal.has_value());
    CHECK(recovery.refusal->code == AddonCode::StoreUnwritable);
    CHECK_FALSE(recovery.note.has_value());
    CHECK(recovery.index == StoreIndexMemento{});
    CHECK(store.has(in("packages", lamp())));
    CHECK(store.text(kIndex) == kHalfAList);
    CHECK(store.text(kDamaged) == kHalfAList);
    CHECK(store.recover().note == noteOf(AddonCode::StoreRebuilt, {1, 1, 0}));
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 received adopted"});
}

TEST_CASE("a damaged list that is too long is set aside whole", "[addons][store]") {
    const std::string tooLong = aListThatIsTooLong();
    RecoveredStoreFixture store;
    store.builder().file(kIndex, tooLong);
    CHECK(store.recover().note == noteOf(AddonCode::StoreRebuilt, {0, 0, 0}));
    CHECK(store.text(kDamaged) == tooLong);
    CHECK(store.words().empty());
}

TEST_CASE("a damaged list that cannot be set aside stops nothing", "[addons][store]") {
    const std::string damaged =
        GENERATE(std::string(), std::string(kHalfAList), aListThatIsTooLong());
    const bool isRebuild = !damaged.empty();
    RecoveredStoreFixture store;
    store.builder().switchedOn(lamp());
    if (isRebuild) {
        store.builder().file(kIndex, damaged).earlierEntry(entryOf(lamp(), switchOn));
    } else {
        store.builder().entry(entryOf(walk(), breakIt));
    }
    std::string kept;
    SECTION("a folder has its name") {
        kept = "index.json.damaged/inner.txt";
    }
    SECTION("another case of its name is taken") {
        kept = "INDEX.JSON.DAMAGED";
    }
    SECTION("the rename is refused to the end") {
        store.disk().refuse({.kind = StoreCallKind::Replace}, kDenied, kTriesToTheEnd);
    }
    if (!kept.empty()) {
        store.builder().file(kept, "mine");
    }
    CHECK(store.recover().note == (isRebuild ? noteOf(AddonCode::StoreRebuilt, {1, 0, 0})
                                             : noteOf(AddonCode::StoreRepaired, {1})));
    CHECK(store.words() == Names{"lamp.0 installed on"});
    CHECK((kept.empty() || store.text(kept) == "mine"));
}

TEST_CASE("a list that is out of reach is neither repaired nor built anew", "[addons][store]") {
    RecoveredStoreFixture store;
    std::string newer = textOf({entryOf(walk())});
    newer.replace(newer.find("\"schema\": 1"), 11, "\"schema\": 2");
    store.builder().file(kIndex, newer).package("packages", lamp());
    const IndexLoading loaded = store.load();
    const FolderSnapshot before = store.picture();
    const StoreRecovery recovery = store.recover(loaded, loaded.reading.index);
    CHECK(recovery.code == AddonCode::StoreNewer);
    CHECK(store.picture() == before);
    CHECK(store.calls(StoreCallKind::List).empty());
}

TEST_CASE("a store in order is only looked at", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .received(lamp())
        .earlierEntry(entryOf(maze(), switchOn))
        .file("packages/notes.txt", "mine");
    const bool isEmpty = GENERATE(false, true);
    RecoveredStoreFixture empty("store-recovery-empty");
    empty.builder().withoutIndex();
    RecoveredStoreFixture& looked = isEmpty ? empty : store;
    const IndexLoading loaded = looked.load();
    const FolderSnapshot before = looked.picture();
    const StoreRecovery recovery = looked.recover(loaded, loaded.reading.index);
    CHECK(recovery.index == loaded.reading.index);
    CHECK_FALSE(recovery.note.has_value());
    CHECK_FALSE(recovery.stillNeedsEarlierList);
    CHECK(looked.picture() == before);
    CHECK(looked.calls(StoreCallKind::List).size() == 2);
    CHECK(looked.calls(StoreCallKind::Open).empty());
    CHECK(looked.calls(StoreCallKind::CompareLock).empty());
}

TEST_CASE(
    "what the opening swept from the list is written with the repair, and a lost file is told",
    "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder()
        .entry(entryOf(walk(), markRemoved))
        .entry(entryOf(maze(), switchOn))
        .switchedOn(lamp());
    const IndexLoading loaded = store.load();
    StoreIndexMemento swept = loaded.reading.index;
    swept.entries.erase(swept.entries.begin());
    const StoreRecovery recovery = store.recover(loaded, std::move(swept));
    CHECK(store.words() == Names{"lamp.0 installed on"});
    REQUIRE(recovery.dropped.size() == 1);
    CHECK(recovery.dropped.front().addon.text() == "maze");
    CHECK(store.publishes() == 1);
}

TEST_CASE("the log names each file that is taken in or left alone", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().package("packages", withOtherBytes(walk())).withoutIndex();
    const std::vector<std::string> warnings = test::warningsWhile([&] { store.recover(); });
    CHECK(warnings ==
          std::vector{std::format("The file {} has no entry and is left alone (package.corrupt).",
                                  in("packages", walk()))});
}

TEST_CASE("a rebuild that is stopped or refused at any step is finished by the next opening",
          "[addons][store]") {
    const std::string cavesFile = in("packages", cave());
    PlannedCalls calls = callsBeforeARebuild();
    calls.endsWith("store.incomplete", PlannedCalls::hashOf(cavesFile))
        .endsWith("store.incomplete", {listingOfTheProof()})
        .endsWith("store.incomplete", PlannedCalls::hashOf(cavesFile))
        .keepsTheDamagedList()
        .publishes()
        .moves(cave().fileName(), {{.kind = StoreCallKind::MakeFolder, .names = "received"},
                                   {.kind = StoreCallKind::FlushFolder, .names = "."}});
    const test::StepReport report =
        test::StoreStepIterator::iterate(openingPlan(layOf(layADamagedStore), calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
    CHECK(listAfterAnOpening(layADamagedStore) ==
          Names{"walk.0 installed on", "cave.0 received adopted"});
}

TEST_CASE("a rebuild for a lost folder keeps its entries when it is stopped or refused at any step",
          "[addons][store]") {
    PlannedCalls calls = callsBeforeARebuild();
    calls.keepsTheDamagedList().publishes();
    const test::StepReport report = test::StoreStepIterator::iterate(
        openingPlan(layOf(layADamagedStoreWithALostFolder), calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
    CHECK(listAfterAnOpening(layADamagedStoreWithALostFolder) ==
          Names{"walk.0 installed on package.missing"});
}

TEST_CASE("a repair that is stopped or refused at any step is finished by the next opening",
          "[addons][store]") {
    const std::string cavesFile = in("packages", cave());
    const std::string walksFile = in("packages", walk());
    PlannedCalls calls = callsOfTheLock();
    calls.endsWith("store.index-unreadable", readingsOfTheIndex(1))
        .goesOnAfter(
            {PlannedCalls::kListPackages, PlannedCalls::kListReceived, PlannedCalls::kListRoot})
        .goesOnAfter(PlannedCalls::hashOf(walksFile))
        .keepsTheDamagedList()
        .publishes()
        .goesOnAfter({PlannedCalls::kListPackages, PlannedCalls::kListReceived})
        .endsWith("store.lock-moved", {PlannedCalls::kCompareLock})
        .goesOnAfter({{.kind = StoreCallKind::Remove, .names = in("received", walk())}})
        .goesOnAfter(PlannedCalls::hashOf(cavesFile))
        .goesOnAfter({listingOfTheProof()})
        .goesOnAfter(PlannedCalls::hashOf(cavesFile))
        .publishes()
        .moves(cave().fileName(), {});
    const test::StepReport report =
        test::StoreStepIterator::iterate(openingPlan(layOf(layABrokenEntry), calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
    CHECK(listAfterAnOpening(layABrokenEntry) ==
          Names{"walk.0 installed on", "cave.0 received adopted"});
}
