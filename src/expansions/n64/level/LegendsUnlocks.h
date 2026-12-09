#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/shared/characters/LegendsProgress.h"

namespace gdl::game {

struct LegendsStageUnlock {
    std::string map;
    u32 realm = 0;
    u32 stage = 0;
    u64 requiredObelisks = 0;
    std::vector<std::string> preceding;
};

/** N64 Tower portal admission, not developer-console travel permission. The
 * executable's level-table order is significant: Castle's second stage is
 * castle6 and Ice's boss entry precedes ice6. Unknown destinations stay locked. */
class LegendsN64Unlocks {
public:
    static LegendsN64Unlocks decode(std::span<const u8> program);
    std::span<const LegendsStageUnlock> stages() const { return m_stages; }
    bool isTower(std::string_view map) const;
    bool allows(std::string_view map, const LegendsProgress& party) const;
    /** The wing the Tower stands a party in that comes back from the stage `left`, as a place
     * in formats::kLegendsN64TowerWingRealms: the realm of that stage, while the Tower keeps a
     * point for it (game.bin e006ea30, told of every stage loaded but the Tower) and the party
     * still holds the obelisks its door asks (e006ea88, e006b8a4). None for any other stage:
     * the party stands at the Tower's own entrance (e006ebd0). */
    std::optional<usize> towerWing(std::string_view left, const LegendsProgress& party) const;
    /** Developer command: award only verified N64 gates/pieces and stage IDs. */
    bool unlockAll(LegendsProgress& progress) const;

private:
    std::vector<LegendsStageUnlock> m_stages;
};

} // namespace gdl::game
