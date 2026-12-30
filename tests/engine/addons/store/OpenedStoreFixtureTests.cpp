#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::StoreActEnd;
using test::opened::OpenedStoreFixture;
using test::opened::openTheStore;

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
