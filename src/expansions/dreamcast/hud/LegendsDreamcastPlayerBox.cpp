#include "expansions/dreamcast/hud/LegendsDreamcastPlayerBox.h"

#include <algorithm>
#include <format>

#include "expansions/dreamcast/hud/LegendsDreamcastHudLayout.h"

namespace gdl::game {

namespace {

using Layout = LegendsDreamcastHudLayout;

constexpr std::string_view kStrip = "BK_RUNE_STONE_02";
constexpr std::string_view kLevelLabel = "BTMBK_LEVL";
constexpr std::string_view kGoldLabel = "BTMBK_GOLD";
constexpr std::string_view kHealthLabel = "BTMBK_HELTH";
constexpr std::string_view kKeyIcon = "KEY_ICON";
constexpr std::string_view kThirteenthRuneArt = "RUNE13";

/** Draws `texture` at its own size from (left, top). */
void drawWhole(Canvas& canvas, const Texture* texture, f32 left, f32 top) {
    if (texture != nullptr) {
        canvas.draw(*texture, Rect{left, top, static_cast<f32>(texture->width()),
                                   static_cast<f32>(texture->height())});
    }
}

/** Writes `text` with `font` from (x, y), a negative x centring it on -x. */
void write(Canvas& canvas, const TextPainter* font, s32 x, s32 y, std::string_view text,
           const TextStyle& style) {
    if (font != nullptr && font->ready() && !text.empty()) {
        font->draw(canvas, x, y, text, style);
    }
}

Color inkOf(s32 color) {
    return color >= 0 && static_cast<usize>(color) < Layout::kTextColours.size()
               ? Layout::kTextColours.at(static_cast<usize>(color))
               : Color::white();
}

s32 measure(const TextPainter* font, std::string_view text) {
    return font != nullptr && font->ready() ? font->measure(text) : 0;
}

bool held(u16 bits, usize bit) {
    return (bits & (1U << static_cast<u32>(bit))) != 0;
}

} // namespace

LegendsDreamcastBoxArt
LegendsDreamcastBoxArt::of(const std::function<const Texture*(std::string_view)>& take) {
    LegendsDreamcastBoxArt art;
    art.strip = take(kStrip);
    art.levelLabel = take(kLevelLabel);
    art.goldLabel = take(kGoldLabel);
    art.healthLabel = take(kHealthLabel);
    art.key = take(kKeyIcon);
    for (usize kind = 0; kind < art.potions.size(); ++kind) {
        art.potions.at(kind) = take(StatusBoxPainter::kPotionIcons.at(kind));
    }
    for (usize rune = 0; rune < art.runes.size(); ++rune) {
        art.runes.at(rune) = take(dreamcastRuneArt(rune));
    }
    art.thirteenthRune = take(kThirteenthRuneArt);
    return art;
}

std::string dreamcastRuneArt(usize rune) {
    return std::format("SM_RUNE_{}_{:02}",
                       StatusBoxPainter::kRelicColours.at(
                           rune / static_cast<usize>(StatusBoxPainter::kRunesInColour)),
                       rune % static_cast<usize>(StatusBoxPainter::kRunesInColour) + 1);
}

void drawDreamcastPanelArt(Canvas& canvas, const Texture* texture, f32 left) {
    if (texture == nullptr) {
        return;
    }
    canvas.draw(*texture,
                Rect{left, static_cast<f32>(Layout::kPanelTop), static_cast<f32>(texture->width()),
                     static_cast<f32>(Layout::kPanelRows)},
                Color::white());
}

void drawDreamcastBoxBack(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                          const Texture* panel) {
    const auto left = static_cast<f32>(dreamcastSeatX(seat) + Layout::kArtLeft);
    drawWhole(canvas, art.strip, left, static_cast<f32>(Layout::kStripTop));
    drawDreamcastPanelArt(canvas, panel, left);
}

void drawDreamcastBoxNumbers(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                             const LegendsDreamcastBoxFigures& figures) {
    const s32 x = dreamcastSeatX(seat);
    const TextStyle ink{.color = inkOf(figures.color)};
    drawWhole(canvas, art.levelLabel, static_cast<f32>(x + Layout::kLevelLabel.x),
              static_cast<f32>(Layout::kLevelLabel.y));
    drawWhole(canvas, art.goldLabel, static_cast<f32>(x + Layout::kGoldLabel.x),
              static_cast<f32>(Layout::kGoldLabel.y));
    drawWhole(canvas, art.healthLabel, static_cast<f32>(x + Layout::kHealthLabel.x),
              static_cast<f32>(Layout::kHealthLabel.y));
    write(canvas, art.small, -dreamcastSeatCentre(seat), Layout::kLevelTop,
          std::format("{}", figures.level), TextStyle{});
    const std::string gold = std::format("{}", std::clamp(figures.gold, 0, Layout::kMostGold));
    write(canvas, art.score, dreamcastGoldLeft(measure(art.score, gold), x), Layout::kNumbersTop,
          gold, ink);
    const std::string health =
        std::format("{}", std::clamp(figures.health, 0, Layout::kMostHealth));
    write(canvas, art.score, x + Layout::kHealthRight - measure(art.score, health),
          Layout::kNumbersTop, health, ink);
}

void drawDreamcastBoxCarried(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                             const LegendsDreamcastBoxFigures& figures) {
    const s32 x = dreamcastSeatX(seat);
    const TextStyle ink{.color = inkOf(figures.color)};
    if (figures.keys > 0) {
        drawWhole(canvas, art.key, static_cast<f32>(x + Layout::kKeyIcon.x),
                  static_cast<f32>(Layout::kKeyIcon.y));
        write(canvas, art.score, x + Layout::kKeyCount.x, Layout::kKeyCount.y,
              std::format("{}", figures.keys), ink);
    }
    if (figures.potions > 0) {
        // A kind past the pictures takes the first's, as Dark Legacy's box does.
        const usize kind =
            figures.potionKind >= 0 && static_cast<usize>(figures.potionKind) < art.potions.size()
                ? static_cast<usize>(figures.potionKind)
                : 0;
        drawWhole(canvas, art.potions.at(kind), static_cast<f32>(x + Layout::kPotionIcon.x),
                  static_cast<f32>(Layout::kPotionIcon.y));
        write(canvas, art.score, x + Layout::kPotionCount.x, Layout::kPotionCount.y,
              std::format("{}", figures.potions), ink);
    }
}

void drawDreamcastBoxRunes(Canvas& canvas, const LegendsDreamcastBoxArt& art, usize seat,
                           const LegendsDreamcastBoxFigures& figures) {
    const s32 x = dreamcastSeatX(seat);
    for (usize rune = 0; rune < art.runes.size(); ++rune) {
        if (held(figures.runes, rune)) {
            const auto index = static_cast<s32>(rune);
            const s32 trio = index / StatusBoxPainter::kRunesInColour;
            const s32 left = x + Layout::kRuneLeft + (index * Layout::kRuneStep) + trio;
            drawWhole(canvas, art.runes.at(rune), static_cast<f32>(left),
                      static_cast<f32>(Layout::kRuneTop));
        }
    }
    if ((figures.runes & StatusBoxPainter::kThirteenthRune) != 0) {
        drawWhole(canvas, art.thirteenthRune, static_cast<f32>(x + Layout::kThirteenthRune.x),
                  static_cast<f32>(Layout::kThirteenthRune.y));
    }
}

} // namespace gdl::game
