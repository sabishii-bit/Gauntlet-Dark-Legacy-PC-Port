#pragma once

#include <array>
#include <functional>
#include <string>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/TextPainter.h"

#include "game/hud/StatusBox.h"

namespace gdl::game {

/** What a player's Dreamcast status box shows of the player (FUN_8c0c0f40, FUN_8c0c16e0): the
 * level, gold and health, the keys and the potion thrown next, and the runestones held. */
struct LegendsDreamcastBoxFigures {
    s32 level = 0;
    s32 gold = 0;
    s32 health = 0;
    s32 keys = 0;
    s32 potions = 0;
    s32 potionKind = 0;
    u16 runes = 0;
    s32 color = 0; ///< the costume colour, whose ink the figures take
};

/** The pictures and fonts a player's box is drawn with, borrowed from the look that holds them:
 * the static set's stone strip, labels, key, potions and runestones, and fonts 1 and 4. */
struct LegendsDreamcastBoxArt {
    const Texture* strip = nullptr;       ///< BK_RUNE_STONE_02
    const Texture* levelLabel = nullptr;  ///< BTMBK_LEVL
    const Texture* goldLabel = nullptr;   ///< BTMBK_GOLD
    const Texture* healthLabel = nullptr; ///< BTMBK_HELTH
    const Texture* key = nullptr;         ///< KEY_ICON
    /** The potions' pictures by kind, Dark Legacy's names, which are the Dreamcast's. */
    std::array<const Texture*, StatusBoxPainter::kPotionIcons.size()> potions{};
    /** SM_RUNE_<colour>_0<n>, the runestones in their order. */
    std::array<const Texture*, StatusBoxPainter::kRuneCount> runes{};
    const Texture* thirteenthRune = nullptr; ///< RUNE13
    const TextPainter* small = nullptr;      ///< font 1: the level
    const TextPainter* score = nullptr;      ///< font 4: gold, health and the counts

    /** The box's pictures as `take` gives them by their names in the static set. */
    static LegendsDreamcastBoxArt of(const std::function<const Texture*(std::string_view)>& take);
};

/** The static set's picture of runestone `rune`, three of each colour (FUN_8c0ba060's
 * SM_RUNE_%s_%02d). */
std::string dreamcastRuneArt(usize rune);

/** Panel `texture` whole from `left` at the panels' top, squeezed into the panels' 64 rows as
 * its texture record's half-height flag has the blit drawn (FUN_8c0ed980). */
void drawDreamcastPanelArt(Canvas& canvas, const Texture* texture, f32 left);

/** Seat `seat`'s stone strip over `panel`, the costume's: the deepest of a player's box. */
void drawDreamcastBoxBack(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                          const Texture* panel);

/** The labels, and the level, gold and health, in seat `seat`'s box. */
void drawDreamcastBoxNumbers(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                             const LegendsDreamcastBoxFigures& figures);

/** The keys and the potion thrown next in seat `seat`'s box, each only while any are carried. */
void drawDreamcastBoxCarried(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                             const LegendsDreamcastBoxFigures& figures);

/** The runestones held along seat `seat`'s strip, and the thirteenth at Dark Legacy's place. */
void drawDreamcastBoxRunes(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                           const LegendsDreamcastBoxFigures& figures);

} // namespace gdl::game
