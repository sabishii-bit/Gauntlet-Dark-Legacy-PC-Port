#include <array>
#include <stdexcept>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "game/rollback/ProbeOptionsBuilder.h"

namespace {
using namespace gdl;
using namespace std::literals;

TEST_CASE("native probe separates journal workloads from offline and network probes",
          "[native-probe]") {
    using Options = test::ProbeOptionsBuilder;
    const auto options = Options::parse(std::array{
        "--record"sv, "chain"sv, "--stage"sv, "Tower"sv, "--ticks"sv, "648000"sv, "--rows"sv,
        "--before"sv, "G1,G2"sv, "--aim"sv, "mouse"sv, "--mechanic"sv, "test"sv});
    CHECK(options.rows);
    CHECK(options.ticks == 648'000);
    CHECK(options.before.size() == 2);
    CHECK(options.aim == "mouse");
    CHECK(options.mechanics.size() == 1);
    CHECK(Options::stage({}, options.stage) == game::LevelRef::tower());
    CHECK(Options::usage().find("--input-delay 0..4") != std::string_view::npos);
    CHECK(Options::usage().find("--ticks 1..648000") != std::string_view::npos);
    CHECK_THROWS_AS(Options::parse(std::array{"--record"sv, "chain"sv, "--ticks"sv, "648001"sv}),
                    std::runtime_error);
    CHECK_THROWS_AS(
        Options::parse(std::array{"--report"sv, "offline.jsonl"sv, "--ticks"sv, "36001"sv}),
        std::runtime_error);
    CHECK_THROWS_AS(Options::parse(std::array{"--record"sv, "chain"sv, "--network-role"sv, "host"sv,
                                              "--ticket"sv, "t"sv}),
                    std::runtime_error);
    CHECK_THROWS_AS(Options::parse(std::array{"--record"sv, "chain"sv, "--before"sv, "G1,"sv}),
                    std::runtime_error);
    CHECK_THROWS_AS(Options::parse(std::array{"--follow"sv, "."sv, "--verify-every"sv, "0"sv}),
                    std::runtime_error);
    CHECK_THROWS_AS(Options::parse(std::array{"--follow"sv, "."sv, "--aim"sv, "invalid"sv}),
                    std::runtime_error);
    CHECK(Options::parse(std::array{"--follow"sv, "."sv, "--adopt-ticks"sv, "0"sv, "--rows"sv,
                                    "--fov-offset"sv, "-10"sv})
              .fovOffset == -10);
    const auto net =
        Options::parse(std::array{"--report"sv, "network.jsonl"sv, "--network-role"sv, "guest"sv,
                                  "--ticket"sv, "t"sv, "--input-delay"sv, "4"sv});
    CHECK(net.networkPeer == 2);
    CHECK(net.inputDelay == 4);
}
}
