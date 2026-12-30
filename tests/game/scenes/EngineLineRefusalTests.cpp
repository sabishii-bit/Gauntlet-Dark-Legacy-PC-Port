#include <array>
#include <format>
#include <memory>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/rollback/ConsoleAction.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using test::StepFixture;

constexpr s32 kTicksAfter = 8;
constexpr std::string_view kSoundTail = "at 125000 0 -400000 900000 by 0 3 0";
constexpr std::array<std::string_view, 4> kBrokenTails{
    "at 0125 0 -400000 900000 by 0 3 0", "at 655360001 0 0 3600000 by 8 257 65536",
    "at x y z yaw by addon source serial", "AT 125000 0 -400000 900000 BY 0 3 0"};

struct TypedRefusal {
    std::string_view body;
    std::string_view refusedWithoutTail;
};
constexpr std::array<TypedRefusal, 8> kThings{
    {{"spawn enemy GRU 1 6", "spawn"},
     {"spawn enemy GRU 1 6 E1", "spawn"},
     {"spawn enemy NOBODY 1 6", "spawn enemy NOBODY"},
     {"spawn critter golem", "spawn"},
     {"spawn critter gargoyle LION", "spawn gargoyle lion e1 spare"},
     {"spawn generator GRU 2", "spawn"},
     {"spawn item TIN_CUP", "spawn"},
     {"spawn object OLD_BELL E1", "spawn"}}};

struct Outcome {
    NativeStateDigest::Digest atOnce{};
    NativeStateDigest::Digest later{};
    usize bodies = 0;
    bool operator==(const Outcome&) const = default;
};

struct SaidOutcome {
    std::string answer;
    Outcome outcome;
    bool operator==(const SaidOutcome&) const = default;
};

std::unique_ptr<StepFixture> enteredStage(std::string_view scratchName) {
    auto fixture =
        std::make_unique<StepFixture>(test::SyntheticStageBuilder(scratchName).everything().root());
    fixture->enter();
    return fixture;
}

Outcome outcomeOf(StepFixture& fixture) {
    Outcome outcome{.atOnce = fixture.digest(), .bodies = fixture.bodies().size()};
    fixture.idle(kTicksAfter);
    outcome.later = fixture.digest();
    return outcome;
}

SaidOutcome takenBackAfter(StepFixture& fixture, std::string_view line) {
    const u64 typed = fixture.tick() + 1;
    SaidOutcome said{.answer = fixture.say(std::string(line)), .outcome = {}};
    said.outcome = outcomeOf(fixture);
    REQUIRE(fixture.rewindBefore(typed));
    return said;
}

TEST_CASE("the step of a room answers a placement's tail as any spawn it cannot read, whatever "
          "the numbers are",
          "[game][play-scene][step-fixture][placement-tail]") {
    const auto fixture = enteredStage("engine-line-answers");
    for (const TypedRefusal& thing : kThings) {
        const SaidOutcome refused = takenBackAfter(*fixture, thing.refusedWithoutTail);
        REQUIRE(refused.outcome.bodies == 0);
        const std::string sound = std::format("{} {}", thing.body, kSoundTail);
        CAPTURE(sound);
        REQUIRE(game::ConsoleAction{0, sound}.hasPlacementTail());
        CHECK(takenBackAfter(*fixture, sound) == refused);
        for (const std::string_view tail : kBrokenTails) {
            const std::string broken = std::format("{} {}", thing.body, tail);
            CAPTURE(broken);
            REQUIRE(game::ConsoleAction{0, broken}.hasPlacementTail());
            CHECK(takenBackAfter(*fixture, broken) == refused);
        }
    }
}

TEST_CASE("a placement's tail leaves the step of a room as a tick without a line does",
          "[game][play-scene][step-fixture][placement-tail]") {
    constexpr std::string_view kBody = "spawn enemy GRU 1 2";
    const auto quiet = enteredStage("engine-line-quiet");
    const auto refusing = enteredStage("engine-line-refused");
    const auto placing = enteredStage("engine-line-typed");
    quiet->play();
    refusing->say(std::format("{} {}", kBody, kSoundTail));
    placing->say(std::string(kBody));

    const Outcome without = outcomeOf(*quiet);
    CHECK(outcomeOf(*refusing) == without);
    const Outcome typed = outcomeOf(*placing);
    CHECK(typed.bodies == 2);
    CHECK(typed.atOnce != without.atOnce);
}

} // namespace
