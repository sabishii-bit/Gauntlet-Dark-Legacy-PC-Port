#include "expansions/dreamcast/level/LegendsDreamcastSecretClassStrategy.h"

#include "game/characters/ClassData.h"
#include "game/characters/Progression.h"

namespace gdl::game {

u16 LegendsDreamcastSecretClassStrategy::partnerOf(const CharacterSave& member) {
    if (member.character < kWarriorClass || member.character > kArcherClass) {
        return 0;
    }
    return classUnlockMask(member.character + kStartingClassCount);
}

u16 LegendsDreamcastSecretClassStrategy::earnedBy(const CharacterSave& member) {
    const u16 partner = partnerOf(member);
    return partner != 0 && experienceLevel(member.experience()) >= kPromotionLevel ? partner : 0;
}

void LegendsDreamcastSecretClassStrategy::open(std::span<const CharacterSave* const> party,
                                               u16 unlocked) {
    m_missing = 0;
    for (const auto* member : party) {
        if (member != nullptr) {
            m_missing |= partnerOf(*member);
        }
    }
    m_missing &= static_cast<u16>(~unlocked);
}

std::optional<ImportedClassUnlock>
LegendsDreamcastSecretClassStrategy::observe(s32 player, const CharacterSave& member) {
    if (player < 0 || player >= LegendsPortalVisitor::kSeats) {
        return std::nullopt;
    }
    u16& granted = m_granted[static_cast<usize>(player)];
    const auto fresh = static_cast<u16>(earnedBy(member) & ~granted);
    if (fresh == 0) {
        return std::nullopt;
    }
    granted |= fresh;
    m_missing &= static_cast<u16>(~fresh);
    return ImportedClassUnlock{.player = player, .mask = fresh};
}

} // namespace gdl::game
