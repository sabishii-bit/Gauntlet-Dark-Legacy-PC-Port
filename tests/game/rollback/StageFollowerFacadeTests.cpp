#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"

#include "game/rollback/StageChainProbeBuilder.h"
#include "game/rollback/StageFollowerFacade.h"
#include "game/rollback/StageProbeFixture.h"

namespace {
using namespace gdl;

TEST_CASE(
    "a cold follower checks every owner and both period digest paths under different presentation",
    "[assets][probe-follow]") {
    auto context = std::make_unique<test::StageProbeFixture>("follower-archive");
    auto& options = context->options;
    options.rows = true;
    options.aim = "mouse";
    const auto root = options.record;
    const auto record = test::StageChainProbeBuilder::record(context->device, context->services,
                                                             options, context->identity);
    auto cold = std::make_unique<test::StageProbeFixture>("cold");
    cold->config.camera.horizontalFovDegrees += 10;
    options.record.clear();
    options.follow = root;
    options.adoptTicks = 7;
    options.renderEvery = 20;
    CHECK_THROWS(test::StageFollowerFacade::follow(cold->device, cold->services, options,
                                                   nlohmann::json::object()));
    const auto report =
        test::StageFollowerFacade::follow(cold->device, cold->services, options, cold->identity);
    const auto& verify = report.at("verify");
    CHECK(verify.at("periods_checked") == 5);
    CHECK(verify.at("mismatches_live") == 0);
    CHECK(verify.at("mismatches_saved") == 0);
    CHECK(report.at("replay").at("ticks") == record.at("ticks"));
    CHECK(report.at("replay").at("rate_ticks_per_s").get<f64>() > 0);
    CHECK(cold->device.frames > 0);
    const auto left = readTextFile(root / "rows.jsonl");
    const auto right = readTextFile(root / "follower.jsonl");
    const bool identicalRows = left.substr(left.find('\n')) == right.substr(right.find('\n'));
    CHECK(identicalRows);
}

TEST_CASE("the follower requires a final off-cadence observation and refuses a truncated stream",
          "[assets][probe-follow]") {
    auto context = std::make_unique<test::StageProbeFixture>("last-tick");
    auto& options = context->options;
    options.ticks = 61;
    test::StageChainProbeBuilder::record(context->device, context->services, options,
                                         context->identity);
    options.follow = options.record;
    options.record.clear();
    options.adoptTicks = 0;
    options.verifyEvery = 2;
    const auto report = test::StageFollowerFacade::follow(context->device, context->services,
                                                          options, context->identity);
    CHECK(report.at("verify").at("periods_checked") == 2);
    auto bytes = readFile(options.follow / "journal.bin");
    REQUIRE_FALSE(bytes.empty());
    bytes.pop_back();
    writeFile(options.follow / "journal.bin", bytes);
    options.report = options.follow / "bad.json";
    CHECK_THROWS(test::StageFollowerFacade::follow(context->device, context->services, options,
                                                   context->identity));
    CHECK_FALSE(std::filesystem::exists(options.report));
}
}
