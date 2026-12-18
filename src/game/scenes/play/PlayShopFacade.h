#pragma once
#include <optional>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"

#include "game/characters/ClassData.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace gdl::game {
class PlayShopFacade {
public:
    PlayShopFacade(const PlayLevelContext& levelRef, PlayPartyFacade& partyRef,
                   PlayOutputFacade& outputRef)
        : m_level(levelRef), m_party(partyRef), m_output(outputRef) {}

    void setCatalog(ShopCatalog catalog);
    const ShopCatalog* catalog() const { return m_catalog ? &*m_catalog : nullptr; }
    bool takesOrders(s32 seat) const;
    const ClassStats* classStats(s32 character) const { return m_party.classes().stats(character); }
    void applyOrders(u64 epoch, u64 tick, const SessionInputs::Frame& inputs);
    void close() {
        disableOrders();
        m_catalog.reset();
    }

    u16 towerShopRows() const { return m_towerShopRows; }
    void disableOrders() { m_towerShopRows = 0; }
    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    u16 m_towerShopRows = 0;

    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayOutputFacade& m_output;
    std::optional<ShopCatalog> m_catalog;
};
}
