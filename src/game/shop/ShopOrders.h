#pragma once

#include "engine/core/Types.h"

#include "game/party/PlayInput.h"

namespace gdl::game {

/** A seat's shop order with the tick it runs on, for showing a trade before the shared
 * simulation reaches it. */
struct TimedShopOrder {
    u64 tick = 0;
    ShopOrder order;
    bool operator==(const TimedShopOrder&) const = default;
};

} // namespace gdl::game
