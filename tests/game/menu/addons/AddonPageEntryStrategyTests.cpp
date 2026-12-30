#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageEntryStrategy.h"

using namespace gdl;
using gdl::game::AddonPageEntryStrategy;

namespace {

struct EntryCondition {
    std::optional<StoreMode> mode;
    bool offeredWithoutRows = false;
};

} // namespace

TEST_CASE("the options offer the page only when there is something to say",
          "[game][menu][addon-page]") {
    CHECK_FALSE(AddonPageEntryStrategy::offersPage(nullptr));

    const std::vector<EntryCondition> conditions{
        {.mode = std::nullopt, .offeredWithoutRows = false},
        {.mode = StoreMode::Empty, .offeredWithoutRows = false},
        {.mode = StoreMode::Waiting, .offeredWithoutRows = true},
        {.mode = StoreMode::Writer, .offeredWithoutRows = true},
        {.mode = StoreMode::Unavailable, .offeredWithoutRows = true},
    };
    for (usize place = 0; place < conditions.size(); ++place) {
        const EntryCondition& condition = conditions.at(place);
        for (const bool settled : {false, true}) {
            CAPTURE(place, settled);
            MountedAddonList list{.mode = condition.mode, .settled = settled, .rows = {}};
            CHECK(AddonPageEntryStrategy::offersPage(&list) == condition.offeredWithoutRows);
            list.rows.push_back({.id = {}, .addon = "night-watch", .kinds = {}});
            CHECK(AddonPageEntryStrategy::offersPage(&list));
        }
    }
}
