#include <chrono>
#include <optional>
#include <stop_token>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/SessionStoreFixture.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreMode.h"

using namespace gdl;
using namespace gdl::test::recovered;
using namespace gdl::test::session;
using namespace std::chrono_literals;

TEST_CASE("a held clock stops at the chosen wait until a stop comes", "[addons][store]") {
    test::StoreClockProxy subject;
    HeldClockProxy clock(subject);
    std::stop_source stop;
    clock.holdTheWait(2);
    CHECK(clock.waitUnlessStopped(200ms, stop.get_token()) == StoreWait::Passed);
    CHECK(subject.elapsed() == 200ms);

    StoreWait held = StoreWait::Passed;
    {
        const std::jthread waiting(
            [&] { held = clock.waitUnlessStopped(200ms, stop.get_token()); });
        CHECK(clock.isHolding());
        stop.request_stop();
    }
    CHECK(held == StoreWait::Stopped);
    CHECK(clock.waits() == 2);
    CHECK(clock.stop().stop_requested());
    CHECK(subject.elapsed() == 200ms);
}

TEST_CASE("the fixture of a session tells an entry's outcome from the list on the disk",
          "[addons][store]") {
    SessionStoreFixture store;
    test::SampleEntry entry = entryOf(walk());
    entry.lastRun = "package.changed";
    store.builder().entry(entry).package("packages", walk()).build();
    CHECK(store.lastRunOf(walk()) == "package.changed");
    CHECK(store.listedEntry(walk())->usedDay == test::kSampleDay);
    CHECK_FALSE(store.listedEntry(maze()).has_value());
    CHECK(store.lastRunOf(maze()) == "no entry");
}

TEST_CASE("the fixture meets a session after its list is on the disk", "[addons][store]") {
    SessionStoreFixture store;
    store.leaveAnEntryToFinish();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(saved.isReached());
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(listInMode(session, StoreMode::Writer)->rows.size() == 1);
}
