#include "game/scenes/play/PlayShopFacade.h"

#include <utility>

#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {
void PlayShopFacade::setCatalog(ShopCatalog catalog) {
    m_towerShopRows = static_cast<u16>(catalog.items().size());
    m_catalog = std::move(catalog);
}

bool PlayShopFacade::takesOrders(s32 seat) const {
    const LevelWorld* world = m_level.world();
    if (m_towerShopRows == 0 || !m_catalog || world == nullptr || !world->isTower() ||
        world->imported() != nullptr) {
        return false;
    }
    const PlayerRuntime* member = m_party.runtime(seat);
    return member != nullptr && !member->departed;
}

void PlayShopFacade::applyOrders(u64 epoch, u64 tick, const SessionInputs::Frame& inputs) {
    if (!m_level.isOpen()) {
        return;
    }
    for (PlayerRuntime& member : m_party.simulation()) {
        const s32 seat = member.actor.player();
        if (seat < 0 || seat >= PlayLevelContext::kPlayerCount) {
            continue;
        }
        const ShopOrder order = inputs[static_cast<usize>(seat)].shopOrder;
        if (order.kind == ShopOrder::Kind::None || !takesOrders(seat)) {
            continue;
        }
        const bool leaves = order.kind == ShopOrder::Kind::Leave;
        if (!leaves) {
            if (m_party.gameOver().active() || member.life != PlayerLife::Standing) {
                continue;
            }
            CharacterSave& save = member.actor.save();
            const ClassStats* stats = classStats(save.character);
            if (stats == nullptr) {
                continue;
            }
            const ShopResult result =
                applyShopOrder(save, *stats, *m_catalog, order,
                               towerShopPotion(epoch, tick, static_cast<u8>(seat)));
            if (result != ShopResult::Bought && result != ShopResult::Sold) {
                continue;
            }
            m_party.restat(seat);
        }
        if (auto profile = CharacterProfile::capture(member.actor.save())) {
            m_output.emitOutput(play_records::ShopReceipt{
                .seat = static_cast<u8>(seat), .leaves = leaves, .profile = std::move(*profile)});
        }
    }
}
void PlayShopFacade::saveControl(PlayControlState& out) const {
    out.towerShopRows = m_towerShopRows;
}
void PlayShopFacade::restoreControl(const PlayControlState& in) {
    m_towerShopRows = in.towerShopRows;
}
}
