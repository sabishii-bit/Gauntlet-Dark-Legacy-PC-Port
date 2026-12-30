#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PackagePartImageAdapter.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/SessionStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

#include "LogCapture.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using namespace gdl::test::session;
using namespace std::chrono_literals;
using test::FolderSnapshot;
using test::kSampleDay;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

constexpr usize kReadAtOnce = 65'536;
constexpr std::string_view kPendingList = "index.json.new";
constexpr std::string_view kOlderOutcome = "package.unreadable";

PackageId idOf(const SamplePackage& package) {
    return PackageIdTextAdapter::fromText(package.id).value();
}

std::string wordsOf(const AddonRow& row) {
    constexpr std::array<std::string_view, 4> kStates{"waits", "mounted", "left out", "stopped"};
    const std::string words =
        row.addon + " " + std::string(kStates.at(std::to_underlying(row.state)));
    return row.code ? words + " " + *row.code : words;
}

Names wordsOf(const MountedAddonList& list) {
    Names words;
    for (const AddonRow& row : list.rows) {
        words.push_back(wordsOf(row));
    }
    return words;
}

SampleEntry switchedOnWith(const SamplePackage& package, std::string_view problem,
                           std::string_view lastRun) {
    return entryOf(package, [&](SampleEntry& entry) {
        entry.enabled = true;
        entry.problem = problem;
        entry.lastRun = lastRun;
    });
}

SampleEntry receivedAndOn(const SamplePackage& package) {
    return entryOf(package, [](SampleEntry& entry) {
        receive(entry);
        switchOn(entry);
    });
}

usize callsOf(const SessionStoreFixture& store, StoreCallKind kind, const std::string& name) {
    return static_cast<usize>(
        std::ranges::count(store.calls(kind), std::filesystem::path(name), &StoreCall::name));
}

void pauseAt(SessionStoreFixture& store, test::ChosenCall chosen, MeetingPoint& reached,
             MeetingPoint& mayGoOn) {
    store.disk().refuseWhile(std::move(chosen), kDenied, [&] {
        reached.arrive();
        return !mayGoOn.isReached();
    });
}

AddonFromAFolder fromAFolder(const SamplePackage& package) {
    const auto image = std::make_shared<const std::vector<u8>>(package.bytes);
    PackageMemoryAdapter source(*image);
    JudgedPackage judged =
        game::StoredLabelsBuilder::judgeOf("1.2.0")(source, IntakeDepth::Full, idOf(package));
    const auto accepted =
        std::make_shared<const AcceptedPackage>(*std::move(judged.result.accepted));
    return {.mounted = std::make_shared<const MountedAddon>(
                MountedAddon{.id = idOf(package),
                             .addon = package.addon,
                             .origin = AddonOrigin::File,
                             .package = accepted,
                             .settingValues = {},
                             .parts = std::make_shared<PackagePartImageAdapter>(image, accepted)}),
            .kinds = judged.labels.value().kinds};
}

struct UnusableStore {
    std::string_view name;
    StoreMode mode = StoreMode::Empty;
    std::function<AddonSessionRequest(SessionStoreFixture&)> request;
};

std::vector<UnusableStore> unusableStores() {
    return {{.name = "none",
             .mode = StoreMode::Empty,
             .request =
                 [](SessionStoreFixture& store) {
                     AddonSessionRequest request = store.request();
                     request.named.reset();
                     return request;
                 }},
            {.name = "held by another program",
             .mode = StoreMode::Waiting,
             .request =
                 [](SessionStoreFixture& store) {
                     store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 100);
                     store.heldClock().holdTheWait(7);
                     return store.requestWithTheHeldClock();
                 }},
            {.name = "not to be locked",
             .mode = StoreMode::Unavailable,
             .request = [](SessionStoreFixture& store) {
                 store.disk().answerLock(FileLockOutcome::CannotLock, kFull);
                 return store.request();
             }}};
}

} // namespace

TEST_CASE("the enabled add-ons are mounted one after another, and each is ready when it is read",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .installed(cave())
        .entry(receivedAndOn(lamp()))
        .package("received", lamp())
        .switchedOn(maze());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    MeetingPoint secondIsRead;
    MeetingPoint mayGoOn;
    pauseAt(store, {.kind = StoreCallKind::Read, .name = in("received", lamp())}, secondIsRead,
            mayGoOn);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(secondIsRead.isReached());
    const std::shared_ptr<const MountedAddonList> half = session.mounted();
    CHECK(half->mode == StoreMode::Writer);
    CHECK_FALSE(half->settled);
    CHECK(wordsOf(*half) == Names{"walk mounted", "lamp waits", "maze waits"});
    mayGoOn.arrive();

    const std::shared_ptr<const MountedAddonList> whole = listInMode(session, StoreMode::Writer);
    CHECK(wordsOf(*whole) == Names{"walk mounted", "lamp mounted", "maze mounted"});
    CHECK(wordsOf(*half) == Names{"walk mounted", "lamp waits", "maze waits"});
    CHECK(whole->rows.at(1).mounted->origin == AddonOrigin::Room);
    CHECK(whole->rows.at(0).mounted->parts->readPart(0).has_value());
    session.close();
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", cave())) == 0);
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that is not the one that was installed is left out, and the next one is not",
          "[addons][store]") {
    SessionStoreFixture store;
    SampleEntry tooLong = entryOf(maze(), switchOn);
    tooLong.bytes += 1;
    store.builder()
        .entry(entryOf(lamp(), switchOn))
        .package("packages", withOtherBytes(lamp()))
        .entry(tooLong)
        .package("packages", maze())
        .switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    Names told = test::warningsWhile([&] {
        session.open(store.request());
        REQUIRE(saved.isReached());
        CHECK(wordsOf(*session.mounted()) == Names{"lamp left out package.corrupt",
                                                   "maze left out package.corrupt",
                                                   "walk mounted"});
        CHECK(store.words() == Names{"lamp.0 installed on package.corrupt",
                                     "maze.0 installed on package.corrupt", "walk.0 installed on"});
        CHECK(store.lastRunOf(lamp()) == "package.corrupt");
        CHECK(store.lastRunOf(maze()) == "package.corrupt");
        CHECK(store.lastRunOf(walk()).empty());
        session.close();
    });
    CHECK(told == Names{"add-on lamp (" + lamp().id + ") left out: package.corrupt",
                        "add-on maze (" + maze().id + ") left out: package.corrupt"});
    CHECK(callsOf(store, StoreCallKind::Read, in("packages", maze())) == 0);
    CHECK(store.publishes() == 1);
    CHECK(store.has(in("packages", lamp())));
}

TEST_CASE("an add-on whose file is not there to be read is left out and never opened",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(lamp())
        .switchedOn(maze())
        .entry(receivedAndOn(cave()))
        .withoutFolder("received")
        .switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    store.disk()
        .answerLook(in("packages", lamp()), lookWith(FilePresence::NotLocal))
        .answerLook(in("packages", maze()), lookWith(FilePresence::Link));
    AddonSessionFacade session;
    session.open(store.request());
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"lamp left out package.not-local", "maze left out package.not-regular",
                "cave left out package.missing", "walk mounted"});
    session.close();
    CHECK(store.lastRunOf(lamp()) == "package.not-local");
    CHECK(store.lastRunOf(maze()) == "package.not-regular");
    CHECK(store.lastRunOf(cave()) == "package.missing");
    for (const SamplePackage& package : {lamp(), maze()}) {
        CHECK(callsOf(store, StoreCallKind::Open, in("packages", package)) == 0);
    }
}

TEST_CASE("a file that goes between the opening and its turn is told as the outcome alone",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(lamp()).switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    store.disk().refuseWhile({.kind = StoreCallKind::Open, .name = in("packages", lamp())}, kDenied,
                             [&] {
                                 std::filesystem::remove(store.root() / in("packages", lamp()));
                                 return false;
                             });
    AddonSessionFacade session;
    session.open(store.request());
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"lamp left out package.missing", "walk mounted"});
    session.close();
    CHECK(store.lastRunOf(lamp()) == "package.missing");
    CHECK(store.words() == Names{"lamp.0 installed on", "walk.0 installed on"});
}

TEST_CASE("what an earlier run noted keeps no add-on out and goes with this run",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .entry(switchedOnWith(walk(), "package.corrupt", "package.corrupt"))
        .package("packages", walk())
        .entry(entryOf(lamp(), [](SampleEntry& entry) { entry.lastRun = kOlderOutcome; }))
        .package("packages", lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(saved.isReached());
    CHECK(wordsOf(*session.mounted()) == Names{"walk mounted"});
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 installed"});
    CHECK(store.lastRunOf(walk()).empty());
    CHECK(store.lastRunOf(lamp()).empty());
    session.close();
    CHECK(store.publishes() == 1);
}

TEST_CASE("all held files of a start share one window of eight seconds, and saving has its own",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(lamp()).switchedOn(maze()).switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    for (const SamplePackage& held : {lamp(), maze()}) {
        store.disk().refuseWhile({.kind = StoreCallKind::Open, .name = in("packages", held)},
                                 kDenied, [] { return true; });
    }
    store.disk().refuse({.kind = StoreCallKind::Create, .name = kPendingList}, kDenied);
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        REQUIRE(saved.isReached());
        CHECK(wordsOf(*session.mounted()) == Names{"lamp left out package.unreadable",
                                                   "maze left out package.unreadable",
                                                   "walk mounted"});
        session.close();
    });
    CHECK(told.empty());
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", lamp())) == kTriesToTheEnd);
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", maze())) == 1);
    CHECK(store.clock().elapsed() == 8s + 200ms);
    CHECK(store.lastRunOf(maze()) == "package.unreadable");
}

TEST_CASE("closing ends the reading of an add-on within the piece in hand, and what was settled "
          "goes out once",
          "[addons][store]") {
    const bool isAnythingSettled = GENERATE(false, true);
    CAPTURE(isAnythingSettled);
    SessionStoreFixture store;
    SamplePackage large = lamp();
    large.bytes.assign(8 * kReadAtOnce, u8{0x5A});
    if (isAnythingSettled) {
        store.builder()
            .entry(entryOf(maze(), switchOn))
            .package("packages", withOtherBytes(maze()));
    }
    store.builder()
        .entry(switchedOnWith(large, "", kOlderOutcome))
        .package("packages", large)
        .entry(switchedOnWith(walk(), "", kOlderOutcome))
        .package("packages", walk());
    store.buildAfterAnEarlierOpening();
    const std::string list = store.text(kIndex);
    const std::string name = in("packages", large);
    MeetingPoint secondPiece;
    store.disk()
        .answerLock(FileLockOutcome::Held)
        .refuseWhile({.kind = StoreCallKind::Read, .name = name, .nth = 2}, kDenied, [&] {
            secondPiece.arrive();
            waitForTheStop(store.heldClock().stop());
            return !store.heldClock().stop().stop_requested();
        });
    AddonSessionFacade session;
    session.open(store.requestWithTheHeldClock());
    REQUIRE(secondPiece.isReached());
    CHECK(store.text(kIndex) == list);
    session.close();

    CHECK(callsOf(store, StoreCallKind::Read, name) == 2);
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", walk())) == 0);
    CHECK(store.publishes() == (isAnythingSettled ? 1 : 0));
    CHECK((store.text(kIndex) == list) == !isAnythingSettled);
    CHECK(store.lastRunOf(maze()) == (isAnythingSettled ? "package.corrupt" : "no entry"));
    CHECK(store.lastRunOf(large) == kOlderOutcome);
    CHECK(store.lastRunOf(walk()) == kOlderOutcome);
    CHECK(store.isLockFree());
}

TEST_CASE("a game that is closed while its store is opened mounts nothing and clears nothing",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .entry(entryOf(lamp(), [](SampleEntry& entry) { entry.lastRun = kOlderOutcome; }))
        .package("packages", lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    MeetingPoint isOpening;
    store.disk()
        .answerLock(FileLockOutcome::Held)
        .refuseWhile({.kind = StoreCallKind::List, .name = "packages"}, kDenied, [&] {
            isOpening.arrive();
            waitForTheStop(store.heldClock().stop());
            return !store.heldClock().stop().stop_requested();
        });
    AddonSessionFacade session;
    session.open(store.requestWithTheHeldClock());
    REQUIRE(isOpening.isReached());
    session.close();
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", walk())) == 0);
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that stops because the game is closed is not noted", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    MeetingPoint isReading;
    AddonSessionFacade session;
    store.disk()
        .answerLock(FileLockOutcome::Held)
        .refuseWhile({.kind = StoreCallKind::Read, .name = in("packages", lamp())}, kDenied, [&] {
            isReading.arrive();
            waitForTheStop(store.heldClock().stop());
            session.noteStopped(idOf(walk()), AddonCode::PackageChanged);
            return !store.heldClock().stop().stop_requested();
        });
    session.open(store.requestWithTheHeldClock());
    REQUIRE(isReading.isReached());
    CHECK(wordsOf(*session.mounted()) == Names{"walk mounted", "lamp waits"});
    session.close();
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that stops is saved at once, and its first stop stands", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(store.request());
    const std::shared_ptr<const MountedAddonList> before = listInMode(session, StoreMode::Writer);
    session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
    session.noteStopped(idOf(walk()), AddonCode::PackageChanged);
    session.noteStopped(idOf(cave()), AddonCode::PackageChanged);
    REQUIRE(saved.isReached());
    CHECK(store.lastRunOf(walk()) == "definition.field");
    CHECK(wordsOf(*session.mounted()) == Names{"walk stopped definition.field", "lamp mounted"});
    CHECK(session.mounted()->rows.front().mounted == nullptr);
    CHECK(wordsOf(*before) == Names{"walk mounted", "lamp mounted"});
    session.close();
    CHECK(store.publishes() == 1);
    CHECK(store.lastRunOf(walk()) == "definition.field");
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 installed on"});
}

TEST_CASE("an add-on whose file changed is stopped by the reading of its part", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(store.request());
    const std::shared_ptr<const MountedAddonList> list = listInMode(session, StoreMode::Writer);
    store.disk().refuse({.kind = StoreCallKind::Read, .name = in("packages", walk())}, kFull);
    CHECK_FALSE(list->rows.front().mounted->parts->readPart(0).has_value());
    REQUIRE(saved.isReached());
    CHECK(store.lastRunOf(walk()) == "package.changed");
    CHECK(wordsOf(*session.mounted()) == Names{"walk stopped package.changed"});
}

TEST_CASE("a stop that is told while others are read is saved before the last one is read",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp()).switchedOn(maze());
    store.buildAfterAnEarlierOpening();
    MeetingPoint secondIsRead;
    MeetingPoint secondMayGoOn;
    MeetingPoint thirdIsRead;
    MeetingPoint thirdMayGoOn;
    pauseAt(store, {.kind = StoreCallKind::Read, .name = in("packages", lamp())}, secondIsRead,
            secondMayGoOn);
    pauseAt(store, {.kind = StoreCallKind::Read, .name = in("packages", maze())}, thirdIsRead,
            thirdMayGoOn);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(secondIsRead.isReached());
    session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
    secondMayGoOn.arrive();
    REQUIRE(thirdIsRead.isReached());
    CHECK(store.lastRunOf(walk()) == "definition.field");
    CHECK(wordsOf(*session.mounted()) ==
          Names{"walk stopped definition.field", "lamp mounted", "maze waits"});
    thirdMayGoOn.arrive();
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"walk stopped definition.field", "lamp mounted", "maze mounted"});
}

TEST_CASE("a stop that is told just before the close is kept, and one after it is dropped",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    std::shared_ptr<const MountedAddonList> list;
    {
        AddonSessionFacade session;
        session.open(store.request());
        list = listInMode(session, StoreMode::Writer);
        session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
        session.close();
        CHECK(store.publishes() == 1);
        session.noteStopped(idOf(lamp()), AddonCode::DefinitionField);
        session.noteLevelStarted();
        session.close();
    }
    store.disk().refuse({.kind = StoreCallKind::Read, .name = in("packages", lamp())}, kFull);
    CHECK_FALSE(list->rows.at(1).mounted->parts->readPart(0).has_value());
    CHECK(store.lastRunOf(walk()) == "definition.field");
    CHECK(store.lastRunOf(lamp()).empty());
    CHECK(store.listedEntry(lamp())->usedDay == kSampleDay);
    CHECK(store.publishes() == 1);
}

TEST_CASE("what kept an add-on out waits when it cannot be saved, and goes out at the close",
          "[addons][store]") {
    const test::ChosenCall refused =
        GENERATE(test::ChosenCall{.kind = StoreCallKind::Create, .name = "index.json.new"},
                 test::ChosenCall{.kind = StoreCallKind::Write, .name = "index.json.new"},
                 test::ChosenCall{.kind = StoreCallKind::Flush, .name = "index.json.new"},
                 test::ChosenCall{.kind = StoreCallKind::Close, .name = "index.json.new"},
                 test::ChosenCall{.kind = StoreCallKind::Replace, .name = "index.json.new"});
    CAPTURE(std::to_underlying(refused.kind.value()));
    SessionStoreFixture store;
    store.builder()
        .entry(entryOf(lamp(), switchOn))
        .package("packages", withOtherBytes(lamp()))
        .switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    const std::string before = store.text(kIndex);
    MeetingPoint isRefused;
    std::string atTheClose;
    store.disk()
        .refuseWhile(refused, kFull,
                     [&, isFirst = true]() mutable {
                         isRefused.arrive();
                         return std::exchange(isFirst, false);
                     })
        .refuseWhile({.kind = StoreCallKind::Create, .name = kPendingList, .nth = 2}, kFull, [&] {
            atTheClose = store.text(kIndex);
            return false;
        });
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        REQUIRE(isRefused.isReached());
        CHECK(wordsOf(*session.mounted()) ==
              Names{"lamp left out package.corrupt", "walk mounted"});
        session.close();
    });
    CHECK(told == Names{"add-ons: a change to " + store.place() +
                        "waits to be saved: store.publish-deferred, store.unwritable (system "
                        "error " +
                        std::to_string(kFull.number) + ")"});
    CHECK(atTheClose == before);
    CHECK(store.publishes() == (refused.kind == StoreCallKind::Replace ? 2 : 1));
    CHECK(store.lastRunOf(lamp()) == "package.corrupt");
}

TEST_CASE("a level sets the day of the mounted shared add-ons and is saved once a day",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .installed(cave())
        .entry(entryOf(lamp(), switchOn))
        .package("packages", withOtherBytes(lamp()));
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    MeetingPoint savedAgain;
    store.meetWhenTheListIsSaved(savedAgain, 2);
    MeetingPoint savedOnTheNextDay;
    store.meetWhenTheListIsSaved(savedOnTheNextDay, 3);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(saved.isReached());
    CHECK(store.listedEntry(walk())->usedDay == kSampleDay);

    session.noteLevelStarted();
    session.noteLevelStarted();
    REQUIRE(savedAgain.isReached());
    CHECK(store.listedEntry(walk())->usedDay == kToday);
    CHECK(store.listedEntry(cave())->usedDay == kSampleDay);
    CHECK(store.listedEntry(lamp())->usedDay == kSampleDay);
    store.clock().setDay(kToday + 1);
    session.noteLevelStarted();
    REQUIRE(savedOnTheNextDay.isReached());
    CHECK(store.listedEntry(walk())->usedDay == kToday + 1);
    session.close();
    CHECK(store.publishes() == 3);
}

TEST_CASE("a level that starts while add-ons are read counts those that are in use by then",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(cave()).switchedOn(lamp()).switchedOn(maze());
    store.buildAfterAnEarlierOpening();
    MeetingPoint thirdIsRead;
    MeetingPoint mayGoOn;
    pauseAt(store, {.kind = StoreCallKind::Read, .name = in("packages", lamp())}, thirdIsRead,
            mayGoOn);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(thirdIsRead.isReached());
    session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
    session.noteLevelStarted();
    CHECK(wordsOf(*session.mounted()) ==
          Names{"walk mounted", "cave mounted", "lamp waits", "maze waits"});
    mayGoOn.arrive();
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"walk stopped definition.field", "cave mounted", "lamp mounted", "maze mounted"});
    session.close();
    CHECK(store.listedEntry(walk())->usedDay == kSampleDay);
    CHECK(store.listedEntry(cave())->usedDay == kToday);
    CHECK(store.listedEntry(lamp())->usedDay == kSampleDay);
    CHECK(store.listedEntry(maze())->usedDay == kSampleDay);
}

TEST_CASE("a level that starts while the store is opened counts no add-on", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    MeetingPoint isOpening;
    MeetingPoint mayGoOn;
    pauseAt(store, {.kind = StoreCallKind::List, .name = "packages"}, isOpening, mayGoOn);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(isOpening.isReached());
    CHECK(session.mounted()->rows.empty());
    session.noteLevelStarted();
    mayGoOn.arrive();
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"walk mounted", "lamp mounted"});
    session.close();
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("the start itself sets the day of the local add-ons that it mounts", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    AddonSessionRequest request = store.request();
    request.means.judge = [ordinary = request.means.judge](PackageSource& source, IntakeDepth depth,
                                                           const PackageId& id) {
        JudgedPackage judged = ordinary(source, depth, id);
        if (judged.labels && id == idOf(walk())) {
            judged.labels->packageClass = PackageClass::Local;
        }
        return judged;
    };
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(std::move(request));
    REQUIRE(saved.isReached());
    CHECK(store.listedEntry(walk())->usedDay == kToday);
    CHECK(store.listedEntry(lamp())->usedDay == kSampleDay);
    session.close();
    CHECK(store.publishes() == 1);
}

TEST_CASE("the package from a folder takes the place of its installed version and changes no entry",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(lamp())
        .entry(switchedOnWith(walk(), "package.corrupt", kOlderOutcome))
        .package("packages", walk())
        .switchedOn(maze());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    AddonSessionRequest request = store.request();
    request.played = fromAFolder(laterWalk());
    AddonSessionFacade session;
    session.open(std::move(request));
    CHECK(std::ranges::contains(wordsOf(*session.mounted()), "walk mounted"));
    const std::shared_ptr<const MountedAddonList> list = listInMode(session, StoreMode::Writer);
    CHECK(wordsOf(*list) == Names{"lamp mounted", "walk mounted", "maze mounted"});
    CHECK(list->rows.at(1).id == idOf(laterWalk()));
    session.noteStopped(idOf(laterWalk()), AddonCode::DefinitionField);
    listWhen(session, [](const MountedAddonList& now) {
        return now.rows.at(1).state == AddonRowState::Stopped;
    });
    session.close();
    CHECK(callsOf(store, StoreCallKind::Open, in("packages", walk())) == 0);
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("the day of an installed package stays when the same package is played from a folder",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionRequest request = store.request();
    request.played = fromAFolder(walk());
    AddonSessionFacade session;
    session.open(std::move(request));
    listInMode(session, StoreMode::Writer);
    session.noteLevelStarted();
    REQUIRE(saved.isReached());
    CHECK(store.listedEntry(walk())->usedDay == kSampleDay);
    CHECK(store.listedEntry(lamp())->usedDay == kToday);
}

TEST_CASE("the package from a folder is mounted from the start, also beside a store that cannot "
          "be used",
          "[addons][store]") {
    for (const UnusableStore& unusable : unusableStores()) {
        CAPTURE(unusable.name);
        SessionStoreFixture store;
        store.builder().switchedOn(lamp());
        store.buildAfterAnEarlierOpening();
        AddonSessionRequest request = unusable.request(store);
        request.played = fromAFolder(walk());
        AddonSessionFacade session;
        session.open(std::move(request));
        CHECK(wordsOf(*session.mounted()) == Names{"walk mounted"});
        const std::shared_ptr<const MountedAddonList> list = listInMode(session, unusable.mode);
        CHECK(wordsOf(*list) == Names{"walk mounted"});
        CHECK(list->rows.front().mounted->parts->readPart(0).has_value());
        session.noteLevelStarted();
        session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
        if (unusable.mode != StoreMode::Waiting) {
            listWhen(session, [](const MountedAddonList& now) {
                return wordsOf(now) == Names{"walk stopped definition.field"};
            });
        }
        session.close();
        CHECK(store.publishes() == 0);
    }
}

TEST_CASE("a failure while the add-ons are saved keeps the mounted ones and writes nothing more",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .entry(entryOf(lamp(), switchOn))
        .package("packages", withOtherBytes(lamp()))
        .switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    store.refuseTheListWhile([]() -> bool { throw std::bad_alloc(); });
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        const std::shared_ptr<const MountedAddonList> list =
            listInMode(session, StoreMode::Unavailable);
        CHECK(wordsOf(*list) == Names{"lamp left out package.corrupt", "walk mounted"});
        CHECK_FALSE(list->modeCode.has_value());
        CHECK_FALSE(store.isLockFree());
        session.noteStopped(idOf(walk()), AddonCode::DefinitionField);
        listWhen(session, [](const MountedAddonList& now) {
            return now.rows.back().state == AddonRowState::Stopped;
        });
        session.close();
    });
    CHECK(told.size() == 1);
    CHECK(callsOf(store, StoreCallKind::Create, std::string(kPendingList)) == 1);
    CHECK(store.picture() == before);
    CHECK(store.isLockFree());
}

TEST_CASE("the close lets every mounted add-on go before it lets the lock go", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    AddonSessionRequest request = store.request();
    request.played = fromAFolder(walk());
    AddonSessionFacade session;
    session.open(std::move(request));
    std::vector<std::weak_ptr<const MountedAddon>> mounted;
    for (const AddonRow& row : listInMode(session, StoreMode::Writer)->rows) {
        mounted.emplace_back(row.mounted);
        CHECK_FALSE(mounted.back().expired());
    }
    REQUIRE(mounted.size() == 2);
    session.close();
    for (const std::weak_ptr<const MountedAddon>& addon : mounted) {
        CHECK(addon.expired());
    }
    CHECK(session.mounted()->rows.empty());
    CHECK(session.mounted()->mode == StoreMode::Writer);
    CHECK(store.isLockFree());
}

TEST_CASE("the log tells once how many add-ons were mounted", "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .entry(entryOf(lamp(), switchOn))
        .package("packages", withOtherBytes(lamp()));
    store.buildAfterAnEarlierOpening();
    const std::string told = test::errorTextWhile([&] {
        log::setRoute(log::Route::ErrorStream);
        AddonSessionFacade session;
        session.open(store.request());
        listInMode(session, StoreMode::Writer);
        session.close();
        log::setRoute(log::Route::Split);
    });
    const std::string_view line = "add-ons: 1 of 2 mounted, 0.00 MiB in 0.00 s";
    const usize place = told.find(line);
    REQUIRE(place != std::string::npos);
    CHECK(told.find("mounted, ", place + line.size()) == std::string::npos);
}
