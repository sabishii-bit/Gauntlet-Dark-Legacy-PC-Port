#pragma once

#include <array>
#include <optional>
#include <span>

#include "engine/core/Types.h"

#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "game/characters/CharacterSave.h"
#include "game/level/ImportedChallenge.h"

namespace gdl::game {

class LegendsDreamcastSecretClassStrategy {
public:
    static constexpr s32 kPromotionLevel = 25;

    static u16 partnerOf(const CharacterSave& member);
    static u16 earnedBy(const CharacterSave& member);

    void open(std::span<const CharacterSave* const> party, u16 unlocked);
    bool mayUnlock() const { return m_missing != 0; }
    std::optional<ImportedClassUnlock> observe(s32 player, const CharacterSave& member);

private:
    template <class Digest>
    friend void visitNativeState(Digest& digest, const LegendsDreamcastSecretClassStrategy& value) {
        digest.values(value.m_missing, value.m_granted);
    }

    u16 m_missing = 0;
    std::array<u16, LegendsPortalVisitor::kSeats> m_granted{};
};

} // namespace gdl::game
