#pragma once
#include <optional>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"

#include "game/characters/ClassData.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"

namespace gdl::game {
class PlayShopFacade {
public:
    PlayShopFacade(PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                   PlayOutputJournal& outputRef)
        : m_session(sessionRef), m_party(partyRef), m_output(outputRef) {}

    void setCatalog(ShopCatalog catalog);
    const ShopCatalog* catalog() const { return m_catalog ? &*m_catalog : nullptr; }
    bool takesOrders(s32 seat) const;
    const ClassStats* classStats(s32 character) const { return m_party.classes().stats(character); }
    void applyOrders(u64 epoch, u64 tick, const SessionInputs::Frame& inputs);
    void close() { m_catalog.reset(); }

private:
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayOutputJournal& m_output;
    std::optional<ShopCatalog> m_catalog;
};
}
