#include "game/shop/ShopOrders.h"

#include <exception>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl::game {
namespace {
constexpr u64 kEpochSpread = 0xD1B54A32D192ED03ULL; ///< odd, to keep near epochs apart
constexpr u64 kTickSpread = 0xC2B2AE3D27D4EB4FULL;  ///< odd, to keep near ticks apart
constexpr u32 kPotionShift = 62;                    ///< the top two bits pick one of four kinds
constexpr s32 kFirstPotion = 1;

/** SplitMix64's step: every bit of `value` stirs every bit of the result. */
u64 splitMix64(u64 value) {
    constexpr u64 kGamma = 0x9E3779B97F4A7C15ULL;
    constexpr u64 kFirstMix = 0xBF58476D1CE4E5B9ULL;
    constexpr u64 kSecondMix = 0x94D049BB133111EBULL;
    constexpr u32 kFirstShift = 30;
    constexpr u32 kSecondShift = 27;
    constexpr u32 kLastShift = 31;
    value += kGamma;
    value = (value ^ (value >> kFirstShift)) * kFirstMix;
    value = (value ^ (value >> kSecondShift)) * kSecondMix;
    return value ^ (value >> kLastShift);
}
} // namespace

s32 towerShopPotion(u64 epoch, u64 tick, u8 seat) {
    const u64 drawn = splitMix64((epoch * kEpochSpread) ^ (tick * kTickSpread) ^ seat);
    return kFirstPotion + static_cast<s32>(drawn >> kPotionShift);
}

ShopResult applyShopOrder(CharacterSave& save, const ClassStats& stats, const ShopCatalog& catalog,
                          ShopOrder order, s32 potionKind) {
    const auto& items = catalog.items();
    if (order.row >= items.size() || items[order.row].type == ShopItem::kExit) {
        return ShopResult::Invalid;
    }
    const ShopItem& item = items[order.row];
    switch (order.kind) {
    case ShopOrder::Kind::Buy: return buyShopItem(save, stats, item, potionKind);
    case ShopOrder::Kind::Sell:
        return sellableShopItem(item) ? sellShopItem(save, item) : ShopResult::Invalid;
    case ShopOrder::Kind::None:
    case ShopOrder::Kind::Leave: break;
    }
    return ShopResult::Invalid;
}

CharacterSave projectShopOrders(CharacterSave save, const ClassStats& stats,
                                const ShopCatalog& catalog, std::span<const TimedShopOrder> orders,
                                u64 epoch, u8 seat) {
    for (const auto& [tick, order] : orders) {
        applyShopOrder(save, stats, catalog, order, towerShopPotion(epoch, tick, seat));
    }
    return save;
}

bool loadShopCatalog(ShopCatalog& catalog, const std::filesystem::path& root, bool expanded,
                     const StringTable* strings) {
    if (expanded && strings == nullptr) {
        return false;
    }
    ShopCatalog loaded;
    if (!loaded.loadRoot(root)) {
        return false;
    }
    if (expanded) {
        try {
            // A catalog without the anchor row keeps its own offers.
            expandShopCatalog(loaded, *strings);
        } catch (const std::exception& e) {
            log::warn("Expanded shop catalog: {}", e.what());
            return false;
        }
    }
    catalog = std::move(loaded);
    return true;
}

} // namespace gdl::game
