#pragma once

#include <filesystem>
#include <span>

#include "engine/assets/ShopCatalog.h"
#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/party/PlayInput.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {

/** A seat's shop order with the tick it runs on, for showing a trade before the shared
 * simulation reaches it. */
struct TimedShopOrder {
    u64 tick = 0;
    ShopOrder order;
    bool operator==(const TimedShopOrder&) const = default;
};

/** The kind (1 to 4) of the potion a seat buys in the tower's shop at a tick of an epoch: the
 * same on every peer and in every replay, since it is drawn from those three alone. */
s32 towerShopPotion(u64 epoch, u64 tick, u8 seat);

/** Runs `order` on `save` by the shop's purchase rules, a Buy as buyShopItem and a Sell as
 * sellShopItem, `potionKind` being the kind a potion bought is. Invalid, changing nothing,
 * for a Leave or no order, a row outside `catalog`, its way out and a row never sold back. */
ShopResult applyShopOrder(CharacterSave& save, const ClassStats& stats, const ShopCatalog& catalog,
                          ShopOrder order, s32 potionKind);

/** `save` as it will stand once the simulation has run `seat`'s `orders` of `epoch`, each at
 * its tick with that tick's potion: what the seat's shop shows while they are under way. */
CharacterSave projectShopOrders(CharacterSave save, const ClassStats& stats,
                                const ShopCatalog& catalog, std::span<const TimedShopOrder> orders,
                                u64 epoch, u8 seat);

/** Reads the shop's catalog under `root` into `catalog`, with the five carried powerups
 * named from `strings` when `expanded`. False, leaving `catalog` as it was, when the catalog
 * cannot be read or is to be expanded without strings. */
bool loadShopCatalog(ShopCatalog& catalog, const std::filesystem::path& root, bool expanded,
                     const StringTable* strings);

} // namespace gdl::game
