#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreStepIterator.h"

using namespace gdl;
using test::PlannedCall;
using test::PlannedCallsBuilder;
using test::StoreCallKind;

namespace {

std::vector<std::string> namesOf(const std::vector<PlannedCall>& calls) {
    std::vector<std::string> names;
    std::ranges::transform(calls, std::back_inserter(names), &PlannedCall::names);
    return names;
}

} // namespace

TEST_CASE("each group of planned calls has its own end, and the order is kept", "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.takesTheLock().readsTheIndex(1).goesOnAfter({PlannedCallsBuilder::kListPackages});
    REQUIRE(namesOf(calls.all()) ==
            std::vector<std::string>{"lock", ".", "index.json", "index.json", "packages"});
    CHECK(calls.all().front().refused.code == "store.busy");
    CHECK(calls.all().front().tries == StoreLimits::kLockTries);
    CHECK(calls.all().at(1).refused.code == "store.index-unreadable");
    CHECK_FALSE(calls.all().at(1).refused.succeeds);
    CHECK(calls.all().back().refused.code.empty());
    CHECK(calls.all().back().refused.succeeds);
    CHECK_FALSE(calls.all().back().refused.endsTheAct);

    calls.tellsAfter("store.unwritable", {PlannedCallsBuilder::kListRoot});
    CHECK(calls.all().back().refused.code == "store.unwritable");
    CHECK(calls.all().back().refused.succeeds);
    CHECK(calls.all().back().refused.endsTheAct);
}

TEST_CASE("a publish compares the lock first and names its waiting file", "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.publishes();
    CHECK(calls.all().front().kind == StoreCallKind::CompareLock);
    CHECK(calls.all().front().refused.code == "store.lock-moved");
    CHECK(calls.all().at(1).names == ".");
    CHECK(calls.all().at(1).refused.code == "store.unwritable");
    CHECK(calls.all().back().kind == StoreCallKind::FlushFolder);
    CHECK(calls.all().back().refused.succeeds);

    PlannedCallsBuilder copy;
    copy.keepsTheDamagedList();
    CHECK(copy.all().front().refused.code == "store.lock-moved");
    CHECK(copy.all().at(2).names == "index.json.damaged");
    CHECK(copy.all().at(3).refused.succeeds);

    CHECK(PlannedCallsBuilder::writingOf("index.json.damaged").back().names ==
          "index.json.new > index.json.damaged");
    CHECK(PlannedCallsBuilder::writingOf("index.json.previous").back().names ==
          "index.json.previous.new > index.json.previous");
}

TEST_CASE("a planned look at the root asks for the launcher's folder first", "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.judgesTheRoot();
    REQUIRE(calls.all().size() == 6);
    CHECK(calls.all().front().names.ends_with("/home/.gdl-launcher"));
    CHECK(calls.all().front().refused.code == "store.root-refused");
    CHECK(calls.all().at(1).names.ends_with("/home/addons"));
    CHECK(calls.all().at(1).refused.succeeds);
    CHECK(calls.all().at(2).kind == StoreCallKind::List);
    CHECK(calls.all().back().names == "incoming");
    CHECK(calls.all().back().refused.code == "store.unwritable");
}

TEST_CASE("no step of keeping the earlier list ends an act", "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.keepsTheEarlierList();
    CHECK(calls.all().size() == 10);
    CHECK(std::ranges::all_of(calls.all(), [](const PlannedCall& call) {
        return call.refused.succeeds && !call.refused.endsTheAct && call.refused.code.empty();
    }));
    CHECK(calls.all().at(8).names == "index.json.previous.new > index.json.previous");
}

TEST_CASE("a planned move names both folders", "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.moves("a.gwad", {{.kind = StoreCallKind::MakeFolder, .names = "received"}});
    CHECK(namesOf(calls.all()) == std::vector<std::string>{"lock", "received", "received",
                                                           "packages/a.gwad > received/a.gwad",
                                                           "received", "packages"});
}

TEST_CASE(
    "a planned opening of a settled store reads the list once and keeps it as the earlier one",
    "[addons][store]") {
    PlannedCallsBuilder calls;
    calls.opensASettledStore();
    CHECK(std::ranges::count(calls.all(), StoreCallKind::TakeLock, &PlannedCall::kind) == 1);
    CHECK(std::ranges::count(calls.all(), StoreCallKind::Read, &PlannedCall::kind) == 1);
    CHECK(std::ranges::count(calls.all(), StoreCallKind::Replace, &PlannedCall::kind) == 1);
    CHECK(calls.all().front().names.ends_with("/home/.gdl-launcher"));
    CHECK(calls.all().at(calls.all().size() - 2).names ==
          "index.json.previous.new > index.json.previous");
}
