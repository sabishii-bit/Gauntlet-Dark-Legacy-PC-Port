#include <utility>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
#include "game/scenes/PlayScene.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {

void PlayScene::setTowerShop(ShopCatalog catalog) {
    m_sim.towerShopRows = static_cast<u16>(catalog.items().size());
    m_towerShop = std::move(catalog);
}

bool PlayScene::takesShopOrders(s32 seat) const {
    if (m_sim.towerShopRows == 0 || !m_towerShop || m_world == nullptr || !m_world->isTower() ||
        m_world->imported() != nullptr) {
        return false;
    }
    const PlayerRuntime* member = runtime(seat);
    return member != nullptr && !member->departed;
}

void PlayScene::applyShopOrders(u64 epoch, u64 tick, const Inputs& inputs) {
    if (!m_open) {
        return;
    }
    for (PlayerRuntime& member : m_players) {
        const s32 seat = member.actor.player();
        if (seat < 0 || seat >= kPlayerCount) {
            continue;
        }
        const ShopOrder order = inputs[static_cast<usize>(seat)].shopOrder;
        if (order.kind == ShopOrder::Kind::None || !takesShopOrders(seat)) {
            continue;
        }
        const bool leaves = order.kind == ShopOrder::Kind::Leave;
        if (!leaves) {
            if (m_sim.gameOver.active() || member.life != PlayerLife::Standing) {
                continue;
            }
            CharacterSave& save = member.actor.save();
            const ClassStats* stats = m_classes.stats(save.character);
            if (stats == nullptr) {
                continue;
            }
            const ShopResult result =
                applyShopOrder(save, *stats, *m_towerShop, order,
                               towerShopPotion(epoch, tick, static_cast<u8>(seat)));
            if (result != ShopResult::Bought && result != ShopResult::Sold) {
                continue;
            }
            restat(seat);
        }
        if (auto profile = CharacterProfile::capture(member.actor.save())) {
            emitOutput(ShopReceiptOutput{
                .seat = static_cast<u8>(seat), .leaves = leaves, .profile = std::move(*profile)});
        }
    }
}

} // namespace gdl::game
