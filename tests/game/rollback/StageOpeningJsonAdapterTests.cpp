#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "game/rollback/StageOpeningJsonAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Adapter = test::StageOpeningJsonAdapter;

TEST_CASE("stage opening records preserve the controls, transient party and exact float bits",
          "[stage-opening]") {
    const LevelCatalog catalog;
    Adapter::Opening opening;
    opening.stage = LevelRef::tower();
    opening.stopTimeTotal = 102.25f;
    auto& seat = opening.members.emplace_back();
    seat.save.name = "PROBE";
    seat.save.gold = 13;
    seat.save.progress().gold = 8;
    seat.slot = 0;
    seat.fallen = true;
    seat.turbo = 0.15f;
    seat.helpHeard = {4, 3};
    seat.resultsCheckpoint = LevelResults::Checkpoint{3, 4, 6};
    auto& options = opening.options;
    options.position = Vec3{-1, 0, 4};
    options.yaw = -0.0f;
    options.welcome = false;
    options.items.push_back({"KEY", {1, 0, 0}});
    options.arrivalWorld = 3;
    options.arriving = true;
    options.beaten = LevelBeaten{3, 2};
    options.gatewayScroll = false;
    options.partyCount = 2;
    options.consoleCheats[2] = {true, false, true};
    const auto bytes = Adapter::encode(catalog, opening);
    const auto restored = Adapter::decode(catalog, bytes);
    CHECK(Adapter::encode(catalog, restored) == bytes);
    REQUIRE(restored.members.size() == 1);
    const auto& member = restored.members.front();
    CHECK(member.save == seat.save);
    CHECK(member.slot == seat.slot);
    CHECK(member.turbo == seat.turbo);
    CHECK(member.fallen);
    CHECK(member.helpHeard == seat.helpHeard);
    CHECK(member.resultsCheckpoint == seat.resultsCheckpoint);
    CHECK(restored.options.welcome == false);
    CHECK(restored.options.beaten == options.beaten);
    CHECK(restored.options.position == options.position);
    CHECK(restored.options.consoleCheats == options.consoleCheats);
    CHECK(restored.stopTimeTotal == opening.stopTimeTotal);
}

TEST_CASE("stage opening rejects corrupt profiles, duplicate seats and unknown stages",
          "[stage-opening]") {
    const LevelCatalog catalog;
    Adapter::Opening opening;
    opening.stage = LevelRef::tower();
    opening.members.emplace_back().save.name = "PROBE";
    const auto bytes = Adapter::encode(catalog, opening);
    auto bad = nlohmann::json::parse(bytes);
    bad["members"][0]["profile"] = "not hex";
    CHECK_THROWS(Adapter::decode(catalog, bad.dump()));
    bad = nlohmann::json::parse(bytes);
    bad["scene"] = 0;
    CHECK_THROWS(Adapter::decode(catalog, bad.dump()));
    opening.members.emplace_back().save.name = "DUP";
    CHECK_THROWS(Adapter::decode(catalog, Adapter::encode(catalog, opening)));
}
}
