#include <array>
#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/app/GauntletInputAdapter.h"

namespace {
using namespace gdl;
using gdl::game::GauntletInputAdapter;

TEST_CASE("Sumner's online reader maps to its own local input slot and never a guest's",
          "[netplay][hint-input]") {
    const std::array<std::optional<u8>, 4> seats{std::nullopt, u8{3}, u8{0}, std::nullopt};
    CHECK(GauntletInputAdapter::dialogueSlot(3, seats) == 1);
    CHECK(GauntletInputAdapter::dialogueSlot(0, seats) == 2);
    CHECK(GauntletInputAdapter::dialogueSlot(1, seats) == -1);
    CHECK(GauntletInputAdapter::dialogueSlot(-1, seats) == -1);
}

}
