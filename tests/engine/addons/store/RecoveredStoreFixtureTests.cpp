#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::StoreCallKind;

TEST_CASE("the words of an entry tell its state and each of its marks", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).entry(entryOf(lamp(), markRemoved)).received(maze());
    store.load();
    CHECK(store.words() ==
          Names{"walk.0 installed on", "lamp.0 installed removing", "maze.0 received"});
}

TEST_CASE("a store is settled when one more recovery changes nothing", "[addons][store]") {
    RecoveredStoreFixture store;
    store.builder().switchedOn(walk()).package("packages", lamp());
    store.load();
    CHECK_FALSE(store.isSettled());
    CHECK(store.publishes() == 1);
    CHECK(store.isSettled());
    CHECK(store.publishes() == 0);
    CHECK(store.calls(StoreCallKind::MoveToFreeName).empty());
}
