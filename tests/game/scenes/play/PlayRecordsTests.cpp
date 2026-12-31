#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayRecords.h"
namespace {
using namespace gdl::game;
TEST_CASE("Play options and output records start with no pending actions", "[play-parts]") {
    const PlayOptions options;
    CHECK_FALSE(options.arriving);
    CHECK_FALSE(options.partyCount);
    CHECK(options.gatewayScroll);
    for (const auto& seat : options.consoleCheats) {
        CHECK(seat == ConsoleCheats{});
    }
    const play_records::RecordedStep step;
    CHECK(step.outcome == PlayOutcome::Running);
    CHECK_FALSE(step.audio);
    CHECK(step.journal.events.empty());
    CHECK(step.consoleReplies.empty());
    CHECK(step.placementReports.empty());
    CHECK(play_records::LocalStep{}.placementReports.empty());
    CHECK(PlaySceneLinks{}.addons == nullptr);
}
}
