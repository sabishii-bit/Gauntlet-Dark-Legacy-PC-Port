#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::ListAfterwards;
using test::StoreActEnd;
using test::opened::inTheOpenStore;
using test::opened::OpenedStoreFixture;
using test::opened::openTheStore;
using test::opened::planOfOnePublish;

TEST_CASE("the fixture tells whether the lock is held and whether one more opening changes a thing",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).package("packages", lamp());
    {
        const StoreOpening opening = store.open();
        REQUIRE(opening.store != nullptr);
        CHECK_FALSE(store.isLockFree());
    }
    CHECK(store.isLockFree());
    CHECK_FALSE(store.opensUnchanged());
    CHECK(store.opensUnchanged());
}

TEST_CASE("an opening as an act tells its end and its code", "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).build();
    const auto act = [&] {
        return openTheStore(
            {.fileSystem = store.disk(), .clock = store.clock(), .root = store.root()});
    };
    const StoreActEnd done = act();
    CHECK(done.succeeds);
    CHECK(done.code.empty());
    const StoreOpening holder = store.open();
    const StoreActEnd refused = act();
    CHECK_FALSE(refused.succeeds);
    CHECK(refused.code == "store.busy");
}

TEST_CASE("an act in the open store tells its own end, or that the store did not open",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().switchedOn(walk()).build();
    const test::StoreAct act = inTheOpenStore([](OpenStore& opened) -> StoreActEnd {
        StoreIndexMemento wanted = opened.index();
        wanted.entries.front().enabled = false;
        return {.succeeds = !opened.publish(wanted).has_value(), .code = "own"};
    });
    const test::StoreStage stage{
        .fileSystem = store.disk(), .clock = store.clock(), .root = store.root()};
    const StoreActEnd done = act(stage);
    CHECK(done.succeeds);
    CHECK(done.code == "own");
    CHECK(done.indexInMemory == store.text(kIndex));
    CHECK(store.words() == Names{"walk.0 installed"});
    const StoreOpening holder = store.open();
    const StoreActEnd refused = act(stage);
    CHECK_FALSE(refused.succeeds);
    CHECK(refused.code == "store.busy");
}

TEST_CASE("a plan of one publish expects the new list once the list got its name",
          "[addons][store]") {
    test::PlannedCallsBuilder calls;
    calls.goesOnAfter({test::PlannedCallsBuilder::kCompareLock}).publishes();
    const test::StoreActPlan plan = planOfOnePublish(nullptr, nullptr, calls.all());
    const auto named =
        std::ranges::find(plan.calls, "index.json.new > index.json", &test::PlannedCall::names);
    REQUIRE(named != plan.calls.end());
    CHECK(std::ranges::all_of(plan.calls.begin(), named, [](const test::PlannedCall& call) {
        return call.afterStop == ListAfterwards::AsBefore &&
               call.refused.list == ListAfterwards::AsBefore;
    }));
    CHECK(std::ranges::all_of(named, plan.calls.end(), [](const test::PlannedCall& call) {
        return call.afterStop == ListAfterwards::AsAfter;
    }));
    CHECK(plan.calls.front().refused.code == "store.lock-moved");
    CHECK(plan.calls.back().refused.list == ListAfterwards::AsAfter);
}
