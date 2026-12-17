#include "expansions/dreamcast/shop/LegendsDreamcastShopLook.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Strings.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/render/Image.h"
#include "engine/ui/Canvas.h"

#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/hud/LegendsDreamcastHudLayout.h"
#include "expansions/dreamcast/hud/LegendsDreamcastPlayerBox.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "expansions/shared/shop/LegendsTally.h"
#include "formats/FontFile.h"
#include "game/characters/Progression.h"
#include "game/shop/InventoryPanel.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {

namespace {

constexpr std::string_view kBankObjects = "objects.rom";
constexpr std::string_view kBankTextures = "textures.rom";
/** The fonts' sheets: the static set's, and the shop set's own strip of figures. */
constexpr std::string_view kTallySheet = "INITIALS_FONT";
constexpr std::string_view kLargeSheet = "FONT32";
constexpr std::string_view kScoreSheet = "SCORE";
constexpr std::string_view kSmallSheet = "8HI_FONTS5";
constexpr std::string_view kStatSheet = "SHOP_ATT9";
/** 8c14864c gives the space of font handles 1, 4 and 6; the other two are set like them. */
constexpr s32 kSmallSpace = 8;
constexpr s32 kScoreSpace = 9;
constexpr s32 kLargeSpace = 16;
constexpr s32 kTallySpace = 12;
constexpr s32 kStatSpace = 8; ///< FUN_8c072100("shop_att9", 8) at 8c0d8f72
/** Table 8c14bb98: the ink of the figures at a column's foot, by the colour its player wears. */
constexpr std::array<Color, 4> kSeatInk{Color::rgba(255, 255, 128), Color::rgba(135, 206, 235),
                                        Color::rgba(255, 192, 224), Color::rgba(128, 255, 128)};
/** The sheets whose soft edges are white weighted by their own coverage, grey where they are
 * part clear: drawn as they are, that grey rims every letter in a darker line. */
constexpr std::array<std::string_view, 2> kCoverageSheets{kLargeSheet, kTallySheet};
/** The stat words at a column's foot (8c0ba2c4, 8c0c11c6) and their figures (8c0c0fa6). */
constexpr std::array<std::string_view, 4> kStatWords{"S4_STRNGTH", "S4_SPEED", "S4_ARMOR",
                                                     "S4_MAGIC"};
constexpr std::array<s32, 4> kStatWordY{322, 325, 328, 331};
constexpr std::array<s32, 4> kStatWordHeight{32, 32, 64, 64};
constexpr std::array<s32, 4> kStatFigureY{326, 336, 346, 356};
constexpr s32 kStatWordX = 18;
constexpr s32 kStatFigureRight = 96;
constexpr s32 kHealthRight = 92;
constexpr s32 kHealthY = 365;
constexpr s32 kKeyY = 325;
constexpr s32 kPotionY = 347;
constexpr s32 kCountX = 18;
constexpr s32 kInShopY = 344;
/** A column's room for a line of the tally's hand: from its inset to its figures' edge. */
constexpr s32 kLineRoom = LegendsDreamcastShopLook::kValueRight[0] -
                          LegendsDreamcastShopLook::kColumnX[0] -
                          LegendsDreamcastShopLook::kTallyInset;
/** How far a word's size is stepped down to fit its room. */
constexpr f32 kFitStep = 0.01f;
constexpr f32 kLeastFit = 0.05f;
/** The shop rows a stat word shimmers for: Dark Legacy's strength, speed, armor and magic. */
constexpr std::array<s32, 4> kStatItemTypes{5, 6, 7, 8};
/** Table 8c14bd20: the potion picture by the potion's kind. */
constexpr std::array<std::string_view, 5> kPotionIcons{
    "POTION_ICON_RED", "POTION_ICON_RED", "POTION_ICON_BLU", "POTION_ICON_YEL", "POTION_ICON_GRE"};
constexpr std::string_view kKeyIcon = "KEY_ICON";

const formats::LegendsMapTexture* pictureIn(std::span<const formats::LegendsMapTexture> bank,
                                            std::string_view name) {
    const auto found = std::ranges::find(bank, name, &formats::LegendsMapTexture::name);
    return found == bank.end() || found->external || found->image.pixels.empty() ? nullptr
                                                                                 : &*found;
}

/** `words` in capitals: the tally's font has no small letters. */
std::string capitals(std::string_view words) {
    std::string upper{words};
    std::ranges::transform(upper, upper.begin(), [](unsigned char letter) {
        return static_cast<char>(letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter);
    });
    return upper;
}

Color withTransparency(Color color, u8 transparency) {
    return color.withAlpha(static_cast<u8>(255 - transparency));
}

/** Whether `item` is the way out of the shop, a word alone on its plate. */
bool wayOut(const ShopItem& item) {
    return item.type == ShopItem::kExit || item.texture.empty() || item.price <= 0;
}

/** `text` without the spaces about it. */
std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(' ');
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(' ') - first + 1);
}

/** The largest size from `most` down at which `text` measures within `room`. */
f32 fittedScale(const LegendsDreamcastShopLook::Measure& measure, std::string_view text, s32 room,
                f32 most) {
    f32 scale = most;
    while (scale > kLeastFit && measure(text, scale) > room) {
        scale -= kFitStep;
    }
    return std::max(scale, kLeastFit);
}

/** The seat a lane is shown in, when it is one of the four. */
std::optional<usize> seatOf(const ShopLane& lane) {
    const s32 seat = lane.member.player;
    return seat >= 0 && seat < 4 ? std::optional{static_cast<usize>(seat)} : std::nullopt;
}

/** The tally's three counts as the Dreamcast shows them, in Dark Legacy's time. */
LegendsTallyLines tallyLines(const LevelTally& tally) {
    const auto& totals = tally.results().totals;
    return legendsTallyLines(tally, LegendsDreamcastShopLook::tallyWeights(totals),
                             LegendsDreamcastShopLook::tallyRates(totals));
}

/** An RGBA8 sheet's texels white, each as opaque as it covers: a letter's colour is then its
 * ink alone. */
std::vector<u8> whitened(std::span<const u8> rgba) {
    std::vector<u8> white(rgba.begin(), rgba.end());
    for (usize i = 0; i + 3 < white.size(); i += 4) {
        white[i] = 255;
        white[i + 1] = 255;
        white[i + 2] = 255;
    }
    return white;
}

/** How far a plate letter moves the pen: FONT32's own, or for a mark it lacks 8hi_fonts5's
 * at the line's height. */
f32 plateAdvance(const LegendsDreamcastShopLook::PlateFonts& fonts, char letter, f32 scale,
                 f32 squeeze) {
    if (letter == ' ' || fonts.large.has(letter)) {
        return fonts.large.advance(letter, scale * squeeze);
    }
    const f32 small = scale * static_cast<f32>(fonts.large.glyphs->height()) /
                      static_cast<f32>(std::max(fonts.small.glyphs->height(), 1));
    return fonts.small.advance(letter, small * squeeze);
}

f32 plateWidth(const LegendsDreamcastShopLook::PlateFonts& fonts, std::string_view text, f32 scale,
               f32 squeeze = 1.0f) {
    f32 width = 0;
    for (const char letter : text) {
        width += plateAdvance(fonts, letter, scale, squeeze);
    }
    return width;
}

/** Letters `text` in FONT32 from (left, top) at `scale`, squeezed across by `squeeze`; what it
 * has no letter for in 8hi_fonts5, as tall as the line. */
void letterLine(PlateLettering& plate, const LegendsDreamcastShopLook::PlateFonts& fonts,
                std::string_view text, f32 left, f32 top, f32 scale, f32 squeeze) {
    const f32 small = scale * static_cast<f32>(fonts.large.glyphs->height()) /
                      static_cast<f32>(std::max(fonts.small.glyphs->height(), 1));
    f32 pen = left;
    for (const char letter : text) {
        if (letter == ' ' || fonts.large.has(letter)) {
            pen += plate.letter(fonts.large, letter, pen, top, scale * squeeze, scale);
        } else {
            pen += plate.letter(fonts.small, letter, pen, top, small * squeeze, small);
        }
    }
}

/** A name line's size and squeeze within `room`: squeezed across to fit, and smaller about the
 * same middle past kLeastSqueeze. */
struct LineFit {
    f32 scale = 0;
    f32 squeeze = 1;
};

LineFit fitLine(const LegendsDreamcastShopLook::PlateFonts& fonts, std::string_view line, f32 scale,
                f32 room) {
    const f32 width = plateWidth(fonts, line, scale);
    LineFit fit{.scale = scale, .squeeze = width > 0 ? std::min(1.0f, room / width) : 1.0f};
    if (fit.squeeze < LegendsDreamcastShopLook::kLeastSqueeze) {
        fit.scale *= fit.squeeze / LegendsDreamcastShopLook::kLeastSqueeze;
        fit.squeeze = LegendsDreamcastShopLook::kLeastSqueeze;
    }
    return fit;
}

} // namespace

std::string_view LegendsDreamcastShopLook::id() const {
    return kLegendsDreamcastHudStyle;
}

LegendsDreamcastShopLook::Foot LegendsDreamcastShopLook::footOf(const ShopLane& lane) {
    if (lane.member.fallen) {
        return Foot::Fallen;
    }
    // Leaving the shop ends a seat's shopping there and then (FUN_8c0d9a00 sets its state to 8):
    // Dark Legacy's stats and inventory pages after Exit are that seat's.
    switch (lane.phase) {
    case ShopPhase::Tally:
    case ShopPhase::BeforeStats:
    case ShopPhase::Shopping: return Foot::Shop;
    case ShopPhase::AfterStats:
    case ShopPhase::Inventory:
    case ShopPhase::FinalStats:
    case ShopPhase::Done: return Foot::Finished;
    }
    return Foot::Finished;
}

f32 LegendsDreamcastShopLook::tallyPileRise(s32 counted, usize pile) {
    const s32 most = kPileMaxima.at(pile);
    const s32 rows = (std::clamp(counted, 0, most) << 8) / most; // whole rows, as the original
    return static_cast<f32>(rows);
}

std::array<s32, 3> LegendsDreamcastShopLook::tallyRates(const std::array<s32, 3>& totals) {
    std::array<s32, 3> rates{};
    for (usize line = 0; line < rates.size(); ++line) {
        rates[line] = std::max(std::max(totals[line], 0) / kTallyFrames, kTallyLeastRate[line]);
    }
    return rates;
}

std::array<f32, 3> LegendsDreamcastShopLook::tallyWeights(const std::array<s32, 3>& totals) {
    const auto rates = tallyRates(totals);
    std::array<f32, 3> weights{};
    for (usize line = 0; line < weights.size(); ++line) {
        const s32 gain = std::max(totals[line], 0);
        weights[line] = static_cast<f32>(std::max((gain + rates[line] - 1) / rates[line], 1));
    }
    return weights;
}

u8 LegendsDreamcastShopLook::rowTransparency(f32 y, u8 base) {
    const f32 rest = static_cast<f32>(base);
    const f32 last = static_cast<f32>(kFirstRowY + (kRowsShown - 1) * kRowPitch);
    f32 transparency = rest;
    if (y < static_cast<f32>(kFirstRowY)) {
        transparency = rest + (255.0f - rest) * (static_cast<f32>(kFirstRowY) - y) /
                                  static_cast<f32>(kRowPitch);
    } else if (y > last) {
        transparency = 255.0f - (255.0f - rest) * (last + static_cast<f32>(kRowPitch) - y) /
                                    static_cast<f32>(kRowPitch);
    }
    return static_cast<u8>(std::clamp(transparency, 0.0f, 255.0f));
}

s32 LegendsDreamcastShopLook::windowTop(s32 top, s32 before, s32 cursor, s32 count, bool atOnce) {
    const s32 last = std::max(count - kRowsShown, 0);
    if (atOnce) {
        // A wrap or a pick by the mouse: the window is put about the row at once.
        return std::clamp(cursor - kRowsShown / 2, 0, last);
    }
    // A press that passed rows the seat cannot choose moves the window a row for each.
    const s32 way = cursor > before ? 1 : -1;
    for (s32 from = before; from != cursor; from += way) {
        const s32 to = from + way;
        if (to > from && from - top > 2 && top < last) {
            ++top;
        } else if (to < from && from - top <= 3 && top > 0) {
            --top;
        }
        const s32 row = to - top;
        if (row > kRowsShown - 1) {
            top += row - (kRowsShown - 1);
        } else if (row < 0) {
            top = to;
        }
        top = std::clamp(top, 0, last);
    }
    return std::clamp(top, 0, last);
}

bool LegendsDreamcastShopLook::movedAtOnce(std::span<const ShopItem> items, const ShopLane& lane,
                                           s32 before, s32 cursor,
                                           std::span<const ShopEvent> events, bool pointed) {
    const auto count = static_cast<s32>(items.size());
    if (before < 0 || cursor < 0 || before >= count || cursor >= count || lane.scrollJump) {
        return true;
    }
    bool stepped = false; // a cue was given for a move
    bool traded = false;  // after a trade the session backs the cursor up without one
    for (const ShopEvent& event : events) {
        if (event.player != lane.member.player) {
            continue;
        }
        if (event.cue == ShopCue::CursorNext || event.cue == ShopCue::CursorPrevious) {
            stepped = true;
            // A cue against the way the cursor went is a wrap, the one move the original puts
            // the window about at once.
            if ((event.cue == ShopCue::CursorNext) != (cursor > before)) {
                return true;
            }
        } else if (event.cue == ShopCue::Bought || event.cue == ShopCue::Sold) {
            traded = true;
        }
    }
    if (!stepped && !traded) {
        return true; // Start's way back to the top gives no cue
    }
    if (!pointed) {
        return false;
    }
    for (s32 row = std::min(before, cursor) + 1; row < std::max(before, cursor); ++row) {
        if (lane.selectable(items[static_cast<usize>(row)])) {
            return true;
        }
    }
    return false;
}

std::array<s32, 4> LegendsDreamcastShopLook::footFigures(const ShopLane& lane) {
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    const auto reveal = lane.statsRevealTicks();
    const f64 ticks = lane.phaseSeconds * 60;
    auto shown = after;
    for (usize i = 0; i < shown.size(); ++i) {
        // The rule the promotion page reveals its figures by, so that the two never differ.
        const bool hidden = lane.phase == ShopPhase::Tally ||
                            (lane.phase == ShopPhase::BeforeStats && !(ticks > reveal.at(i)));
        if (hidden) {
            shown.at(i) = before.at(i);
        }
    }
    return {shown[0], shown[3], shown[1], shown[2]};
}

bool LegendsDreamcastShopLook::rowTraded(const ShopLane& lane, usize row) {
    return row == lane.flashRow && lane.flashTicks > ShopLane::kFlashTicks - kTradeFlashTicks;
}

f32 LegendsDreamcastShopLook::shopPileStep(f32 shown, f32 target, f32 ticks) {
    const f32 step = kShopPilePerTick * ticks;
    return shown < target ? std::min(shown + step, target) : std::max(shown - step, target);
}

bool LegendsDreamcastShopLook::bannerWanted(std::span<const ShopLane> lanes,
                                            std::span<const ShopItem> items) {
    bool anyone = false;
    for (const ShopLane& lane : lanes) {
        if (footOf(lane) != Foot::Shop) {
            continue;
        }
        anyone = true;
        // Dark Legacy's rows stand for the Dreamcast's test of the cheapest price
        // (FUN_8c0d7c00): a seat that can buy nothing holds the banner back.
        const bool buys = std::ranges::any_of(
            items, [&](const ShopItem& item) { return !wayOut(item) && lane.selectable(item); });
        if (lane.phase != ShopPhase::Shopping || !buys) {
            return false;
        }
    }
    return anyone;
}

f32 LegendsDreamcastShopLook::wordScale(const Measure& measure, std::string_view word,
                                        std::string_view figure) {
    return fittedScale(measure, word, kLineRoom - measure(figure, kTallyScale) - kStatsGap,
                       kTallyScale);
}

LegendsDreamcastShopLook::StatsRowFit
LegendsDreamcastShopLook::fitStatsRow(const Measure& measure, std::string_view word,
                                      std::string_view figure) {
    const f32 beside = wordScale(measure, word, figure);
    if (beside >= kLeastStatsScale) {
        return {.scale = beside, .ownLine = false};
    }
    return {.scale = fittedScale(measure, word, kLineRoom, kTallyScale), .ownLine = true};
}

Rect LegendsDreamcastShopLook::inventoryArea(const Rect& area, s32 columnX) {
    const auto left = static_cast<f32>(columnX);
    return {left + (area.x - left) * kInventoryScale, area.y * kInventoryScale,
            area.width * kInventoryScale, area.height * kInventoryScale};
}

std::vector<std::string> LegendsDreamcastShopLook::nameLines(std::string_view description,
                                                             const Measure& measure, f32 room) {
    std::vector<std::string> lines;
    for (std::string_view rest = description; !rest.empty();) {
        const auto end = rest.find('\n');
        if (const std::string_view line = trimmed(rest.substr(0, end)); !line.empty()) {
            lines.emplace_back(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
    const auto squeezeOf = [&](const std::string& line) {
        const s32 width = measure(line, kNameLines[0].scale);
        return width > 0 ? room / static_cast<f32>(width) : 1.0f;
    };
    if (lines.size() > 1) {
        // On one line where it fits as the plates' one-line names do.
        std::string joined;
        for (const std::string& line : lines) {
            joined += joined.empty() ? line : " " + line;
        }
        return squeezeOf(joined) >= kNameJoinSqueeze ? std::vector{joined} : lines;
    }
    if (lines.empty() || squeezeOf(lines.front()) >= kNameBreakSqueeze) {
        return lines;
    }
    // Broken at the space nearest its middle, as the plates' two-line names are.
    const std::string one = lines.front();
    usize best = std::string::npos;
    for (usize at = one.find(' '); at != std::string::npos; at = one.find(' ', at + 1)) {
        const auto middle = one.size() / 2;
        if (best == std::string::npos ||
            std::abs(static_cast<s64>(at) - static_cast<s64>(middle)) <
                std::abs(static_cast<s64>(best) - static_cast<s64>(middle))) {
            best = at;
        }
    }
    if (best == std::string::npos) {
        return lines;
    }
    return {std::string{trimmed(std::string_view{one}.substr(0, best))},
            std::string{trimmed(std::string_view{one}.substr(best + 1))}};
}

LegendsDreamcastShopLook::RowPlate LegendsDreamcastShopLook::letterRow(const PlateFonts& fonts,
                                                                       const PlateText& text) {
    RowPlate plate;
    const std::string name = capitals(text.name);
    if (text.wayOut) {
        // The way out's word alone, high on its own filled pad.
        const auto first = name.find('\n');
        const std::string word{trimmed(std::string_view{name}.substr(0, first))};
        const f32 width = plateWidth(fonts, word, kExitScale);
        const f32 squeeze = width > 0 ? std::min(1.0f, kExitWidth / width) : 1.0f;
        letterLine(plate.lettering, fonts, word, kExitCentre - width * squeeze / 2,
                   kExitTop - kCapitalTop * kExitScale, kExitScale, squeeze);
        plate.lettering.pad(kExitPad, kExitPadReach);
        return plate;
    }
    const f32 scoreHeight = static_cast<f32>(std::max(fonts.score.glyphs->height(), 1));
    const std::string price = std::to_string(text.price);
    const auto measure = [&](std::string_view line, f32 scale) {
        return static_cast<s32>(std::ceil(plateWidth(fonts, line, scale)));
    };
    f32 priceLeft = kRowRight;
    if (text.sale) {
        // The price over what the row sells for, each half the plate high.
        const f32 down = kSaleFigureHeight / scoreHeight;
        const std::string sale = std::to_string(*text.sale);
        const f32 buyLeft = kRowRight - fonts.score.width(price, kSaleAcross);
        plate.lettering.text(fonts.score, price, buyLeft, kSaleBuyTop, kSaleAcross, down);
        const f32 saleLeft = kRowRight - fonts.score.width(sale, kSaleAcross);
        plate.lettering.text(fonts.score, sale, saleLeft, kSaleTop, kSaleAcross, down);
        const f32 markDown =
            kSaleFigureHeight / static_cast<f32>(std::max(fonts.small.glyphs->height(), 1));
        const f32 markLeft =
            saleLeft - kSaleMarkGap - fonts.small.width(text.saleMark, kSaleMarkAcross);
        plate.lettering.text(fonts.small, text.saleMark, markLeft, kSaleTop, kSaleMarkAcross,
                             markDown);
        plate.sale = Rect{markLeft, kSaleTop, kRowRight - markLeft, kSaleFigureHeight};
        plate.price = Rect{buyLeft, kSaleBuyTop, kRowRight - buyLeft, kSaleFigureHeight};
        priceLeft = std::min(buyLeft, markLeft);
    } else {
        priceLeft = kRowRight - fonts.score.width(price, kPriceAcross);
        plate.price = Rect{priceLeft, kRowPriceY, kRowRight - priceLeft, kPriceHeight};
    }
    // The name between the picture and the price, never reaching it.
    const f32 room = priceLeft - kRowNameGap - kRowNameX;
    const auto lines = nameLines(name, measure, room);
    const NameLines& layout =
        kNameLines.at(std::clamp(lines.size(), usize{1}, kNameLines.size()) - 1);
    const usize shown = std::min(lines.size(), kNameLines.size());
    std::array<f32, kNameLines.size()> rooms{};
    rooms.fill(room);
    f32 priceAcross = kPriceAcross;
    const auto smallest = [&](const std::array<f32, kNameLines.size()>& within) {
        f32 least = 1.0f;
        for (usize line = 0; line < shown; ++line) {
            least =
                std::min(least, fitLine(fonts, lines[line], layout.scale, within.at(line)).scale /
                                    layout.scale);
        }
        return least;
    };
    if (!text.sale && smallest(rooms) < kLeastLegible) {
        // Too small beside the full price: the price raised to the sale's upper figure, and the
        // lines under it given the plate's width.
        const f32 raisedLeft = kRowRight - fonts.score.width(price, kSaleAcross);
        std::array<f32, kNameLines.size()> raised{};
        for (usize line = 0; line < shown; ++line) {
            raised.at(line) = layout.tops.at(line) >= kSaleBuyTop + kSaleFigureHeight
                                  ? kRowRight - kRowNameX
                                  : raisedLeft - kRowNameGap - kRowNameX;
        }
        if (smallest(raised) > smallest(rooms)) {
            rooms = raised;
            priceAcross = kSaleAcross;
            plate.price = Rect{raisedLeft, kSaleBuyTop, kRowRight - raisedLeft, kSaleFigureHeight};
        }
    }
    if (!text.sale) {
        plate.lettering.text(fonts.score, price, plate.price.x, plate.price.y, priceAcross,
                             plate.price.height / scoreHeight);
    }
    constexpr f32 kCapitalMiddle = (kCapitalTop + kCapitalBottom) / 2;
    for (usize line = 0; line < shown; ++line) {
        if (!(rooms.at(line) > 0)) {
            continue;
        }
        const LineFit fit = fitLine(fonts, lines[line], layout.scale, rooms.at(line));
        const f32 middle = layout.tops.at(line) + (kCapitalMiddle - kCapitalTop) * layout.scale;
        letterLine(plate.lettering, fonts, lines[line], kRowNameX,
                   middle - kCapitalMiddle * fit.scale, fit.scale, fit.squeeze);
    }
    return plate;
}

void LegendsDreamcastShopLook::loadFont(const std::filesystem::path& file, std::string_view name,
                                        s32 space, std::string_view sheet, Font& font) {
    formats::FontFile parsed;
    try {
        parsed = formats::FontFile::parse(readFile(file));
        if (!parsed.closed) {
            throw FormatError("its glyph table has no end");
        }
    } catch (const std::exception& error) {
        throw FormatError(std::format("{}: {}", name, error.what()));
    }
    std::vector<BitmapGlyph> glyphs;
    glyphs.reserve(parsed.glyphs.size());
    for (const formats::FontGlyph& glyph : parsed.glyphs) {
        glyphs.push_back({.code = glyph.code, .width = glyph.width, .x = glyph.x, .y = glyph.y});
    }
    font.glyphs = BitmapFont::fromGlyphs(parsed.height, space, std::move(glyphs));
    const Texture* const pixels = art(sheet);
    if (pixels == nullptr) {
        throw FormatError(std::format("{}: its sheet {} is missing", name, sheet));
    }
    font.text.setFont(&font.glyphs, pixels);
}

bool LegendsDreamcastShopLook::load(RenderDevice& device, const std::filesystem::path& root,
                                    DarkLegacyShopArt& /*darkLegacy*/,
                                    std::span<const PartyMember> party) {
    const AssetLocator files{root};
    std::array<std::filesystem::path, kRequiredFiles.size()> found;
    for (usize i = 0; i < kRequiredFiles.size(); ++i) {
        const auto file = files.find(kRequiredFiles[i]);
        if (!file) {
            return false;
        }
        found[i] = *file;
    }
    // The static set first, so that the shop set's pictures win a shared name. The plates'
    // fonts' sheets are kept for lettering the plates.
    std::map<std::string, Image, std::less<>> sheets;
    for (const auto& [objects, textures] :
         {std::pair{found[2], found[3]}, std::pair{found[0], found[1]}}) {
        for (const formats::LegendsMapTexture& picture :
             formats::decodeLegendsDreamcastTextures(readFile(objects), readFile(textures))) {
            if (picture.external || picture.image.pixels.empty() || picture.name.empty()) {
                continue;
            }
            const auto& image = picture.image;
            if (picture.name == kLargeSheet || picture.name == kScoreSheet ||
                picture.name == kSmallSheet) {
                sheets.insert_or_assign(picture.name, image);
            }
            m_art.add(picture.name,
                      uploadHudTexture(device, image.width, image.height,
                                       std::ranges::find(kCoverageSheets, picture.name) !=
                                               kCoverageSheets.end()
                                           ? whitened(image.pixels)
                                           : image.pixels));
        }
    }
    loadFont(found[4], kTallyFontFile, kTallySpace, kTallySheet, m_tally);
    loadFont(found[5], kLargeFontFile, kLargeSpace, kLargeSheet, m_large);
    loadFont(found[6], kScoreFontFile, kScoreSpace, kScoreSheet, m_score);
    loadFont(found[7], kSmallFontFile, kSmallSpace, kSmallSheet, m_small);
    loadFont(found[8], kStatFontFile, kStatSpace, kStatSheet, m_stat);
    for (const auto& [sheet, font, ink] : {std::tuple{kLargeSheet, &m_large, &m_largeInk},
                                           std::tuple{kScoreSheet, &m_score, &m_scoreInk},
                                           std::tuple{kSmallSheet, &m_small, &m_smallInk}}) {
        const auto image = sheets.find(sheet);
        if (image == sheets.end()) {
            throw FormatError(std::format("the plates' sheet {} is missing", sheet));
        }
        *ink = PlateFont::of(font->glyphs, image->second.width, image->second.height,
                             image->second.pixels);
    }
    for (const std::string_view colour : kColumnColours) {
        for (const std::string& name :
             {std::format("S1_{}2", colour), std::format("S2_{}", colour)}) {
            if (art(name) == nullptr) {
                throw FormatError(std::format("the shop set has no {}", name));
            }
        }
    }
    for (const std::string_view name : {"SHP_GOLD", "SHP_BONES", "SHP_EXP", "SHP_SCROLL_TOP",
                                        "SHP_SCROLL_BOT", "SHP_SCROLL_TOPFLAP", "S3_LOWR_BORDR",
                                        "SHP_BORDER_BOT", "SELECT_BOARDER", "S3_MID", "S4_MID"}) {
        if (art(name) == nullptr) {
            throw FormatError(std::format("the shop set has no {}", name));
        }
    }
    // The play box a seat shows once it has left the shop, from the static set.
    m_box = LegendsDreamcastBoxArt::of([&](std::string_view name) {
        const Texture* const picture = art(name);
        if (picture == nullptr) {
            throw FormatError(std::format("the static set has no {}", name));
        }
        return picture;
    });
    m_box.small = &m_small.text;
    m_box.score = &m_score.text;
    // A seat's class name and its play box's panel are in its own costume's bank
    // (FUN_8c0c08a0); a class the Dreamcast has none of goes without.
    for (const PartyMember& member : party) {
        const s32 seat = member.player;
        const s32 color = member.save.color;
        const auto code = dreamcastClassCode(member.save.character);
        if (seat < 0 || seat >= 4 || !code || color < 0 ||
            color >= static_cast<s32>(LegendsDreamcastHudLayout::kColourFolders.size())) {
            continue;
        }
        const std::string folder =
            std::format("players/{}/{}", toLowerAscii(*code),
                        LegendsDreamcastHudLayout::kColourFolders[static_cast<usize>(color)]);
        const auto objects = files.find(std::format("{}/{}", folder, kBankObjects));
        const auto textures = files.find(std::format("{}/{}", folder, kBankTextures));
        if (!objects || !textures) {
            continue;
        }
        try {
            const auto bank =
                formats::decodeLegendsDreamcastTextures(readFile(*objects), readFile(*textures));
            if (const auto* banner = pictureIn(bank, std::format("{}_NAME", *code))) {
                const std::string key = std::format("banner:{}", seat);
                m_art.add(key, uploadHudTexture(device, banner->image.width, banner->image.height,
                                                banner->image.pixels));
                m_banners.at(static_cast<usize>(seat)) = art(key);
            }
            const auto colour = dreamcastPanelColour(color);
            if (const auto* panel =
                    colour ? pictureIn(bank, std::format("BTMBK_{}", *colour)) : nullptr) {
                const std::string key = std::format("panel:{}", seat);
                m_art.add(key, uploadHudTexture(device, panel->image.width, panel->image.height,
                                                panel->image.pixels));
                m_panels.at(static_cast<usize>(seat)) = art(key);
            }
        } catch (const std::exception& error) {
            log::warn("Dreamcast shop: {}: {}; its name and panel are left out", folder,
                      error.what());
        }
    }
    return true;
}

Rect LegendsDreamcastShopLook::laneArea(s32 seat) const {
    const auto column = static_cast<usize>(std::clamp(seat, 0, 3));
    return {static_cast<f32>(kColumnX[column]), 0, static_cast<f32>(kColumnWidth),
            static_cast<f32>(kStripY)};
}

bool LegendsDreamcastShopLook::rowsMoving(s32 seat) const noexcept {
    if (seat < 0 || seat >= static_cast<s32>(m_lanes.size())) {
        return false;
    }
    // A list not shown since its seat came to the shop has nothing moving.
    const Lane& state = m_lanes[static_cast<usize>(seat)];
    return state.cursor >= 0 && state.scroll != 0;
}

void LegendsDreamcastShopLook::beginVisit() {
    m_bannerTicks = 0;
    m_drawn = false;
    m_lastSeconds = 0;
    m_lanes = {};
}

void LegendsDreamcastShopLook::picture(ShopLookFrame& frame, std::string_view name, s32 x, s32 y,
                                       s32 width, s32 height, Color color) const {
    if (const Texture* const pixels = art(name)) {
        frame.canvas.draw(*pixels,
                          Rect{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(width),
                               static_cast<f32>(height)},
                          color);
    }
}

void LegendsDreamcastShopLook::drawPile(ShopLookFrame& frame, std::string_view name, s32 seat,
                                        f32 rise) const {
    const Texture* const pixels = art(name);
    if (pixels == nullptr || !(rise > 0)) {
        return;
    }
    // The pile's top stands `rise` over its floor; what would fall below the screen is left
    // off, where the original lets the screen's edge cut it.
    const f32 top = kPileFloor - rise;
    const f32 shown = std::min(kPileRows, 384.0f - top);
    frame.canvas.draw(*pixels,
                      Rect{static_cast<f32>(kColumnX.at(static_cast<usize>(seat))), top,
                           static_cast<f32>(kColumnWidth), shown},
                      Rect{0, 0, 1, shown / kPileRows}, Color::white());
}

void LegendsDreamcastShopLook::drawLevel(ShopLookFrame& frame, const ShopLane& lane,
                                         bool shown) const {
    const auto seat = seatOf(lane);
    if (!seat || !shown) {
        return;
    }
    const std::string level =
        std::format("{} {}", frame.darkLegacy.words("legends.dreamcast.shop.level"),
                    experienceLevel(lane.member.save.experience()));
    m_tally.text.draw(frame.canvas, -kColumnCentre[*seat], kLevelY, level,
                      TextStyle{kTallyScale, Color::white()});
}

void LegendsDreamcastShopLook::drawContinue(ShopLookFrame& frame, const ShopLane& lane,
                                            s32 y) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // The Dreamcast goes on by itself; Dark Legacy waits for its word, lettered here, in the
    // seat's ink while the mouse rests on it.
    const ShopPointerControl control{lane.member.player, lane.phase, ShopPointerAction::Continue,
                                     0};
    const bool hovered = m_hovered[*seat] == control;
    const std::string word = capitals(frame.darkLegacy.words("shop.continue"));
    const s32 width = m_tally.text.measure(word, kTallyScale);
    const s32 left = kColumnCentre[*seat] - width / 2;
    const Color ink = hovered
                          ? kSeatInk[static_cast<usize>(std::clamp(lane.member.save.color, 0, 3))]
                          : Color::white();
    m_tally.text.draw(frame.canvas, left, y, word, TextStyle{kTallyScale, ink});
    frame.controls.add(Rect{static_cast<f32>(left), static_cast<f32>(y), static_cast<f32>(width),
                            static_cast<f32>(m_tally.text.lineHeight(kTallyScale))},
                       control, laneArea(lane.member.player));
}

void LegendsDreamcastShopLook::drawCountLine(ShopLookFrame& frame, usize seat, s32 y,
                                             std::string_view word, std::string_view figure,
                                             Color ink) const {
    // The word smaller where a long figure would meet it, about the same middle.
    const Measure measure = [this](std::string_view text, f32 scale) {
        return m_tally.text.measure(text, scale);
    };
    const f32 scale = wordScale(measure, word, figure);
    m_tally.text.draw(frame.canvas, kColumnX.at(seat) + kTallyInset,
                      y + (m_tally.text.lineHeight(kTallyScale) - m_tally.text.lineHeight(scale)) /
                              2,
                      word, TextStyle{scale, ink});
    m_tally.text.draw(frame.canvas, kValueRight.at(seat) - measure(figure, kTallyScale), y, figure,
                      TextStyle{kTallyScale, ink});
}

void LegendsDreamcastShopLook::drawTallyLines(ShopLookFrame& frame, const ShopLane& lane,
                                              f64 seconds, Lane& state) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    constexpr std::array<std::string_view, 3> kWords{"legends.dreamcast.shop.gold",
                                                     "legends.dreamcast.shop.kills",
                                                     "legends.dreamcast.shop.exp"};
    constexpr std::array<s32, 3> kLineY{kGoldY, kKillsY, kExperienceY};
    // Gold, then kills, then experience, each line shown from when its count begins.
    const LegendsTallyLines lines = tallyLines(lane.tally);
    for (usize pile = 0; pile < kWords.size(); ++pile) {
        if (!lines[pile].started) {
            continue;
        }
        drawCountLine(frame, *seat, kLineY[pile], frame.darkLegacy.words(kWords[pile]),
                      std::to_string(lines[pile].counted), Color::white());
    }
    if (!lane.tally.finished()) {
        state.tallied.reset();
        return;
    }
    if (!state.tallied) {
        state.tallied = seconds;
    }
    // "LEVEL n" blinks for 120 ticks, shown on eight frames of sixteen, then stands.
    const f64 ticks = (seconds - *state.tallied) * 60.0;
    const bool lit = ticks >= kLevelBlinkTicks || ((static_cast<s64>(ticks / 2.0) & 8) != 0);
    drawLevel(frame, lane, lit);
    drawContinue(frame, lane, kExperienceY + 20);
}

const LegendsDreamcastShopLook::Plate& LegendsDreamcastShopLook::plate(ShopLookFrame& frame,
                                                                       const ShopItem& item,
                                                                       bool traded, bool selling) {
    PlateKey key{
        .name = item.description, .price = item.price, .traded = traded, .selling = selling};
    if (const auto found = m_plates.find(key); found != m_plates.end()) {
        return found->second;
    }
    const PlateFonts fonts{.large = m_largeInk, .score = m_scoreInk, .small = m_smallInk};
    const PlateText text{.name = item.description,
                         .price = item.price,
                         .wayOut = wayOut(item),
                         .saleMark = frame.darkLegacy.words("shop.sell"),
                         .sale = selling ? std::optional{item.price * 3 / 4} : std::nullopt};
    const RowPlate lettered = letterRow(fonts, text);
    const auto pixels =
        lettered.lettering.paint(traded ? PlateInk{.ink = kTradedInk, .rings = kTradedRings}
                                        : PlateInk{.ink = kPlateInk, .rings = kPlateRings});
    auto texture = frame.device.createTexture(
        TextureDesc{static_cast<u32>(PlateLettering::kWidth * PlateLettering::kDetail),
                    static_cast<u32>(PlateLettering::kHeight * PlateLettering::kDetail),
                    TextureFilter::Linear, TextureWrap::ClampToEdge},
        pixels);
    return m_plates.insert_or_assign(std::move(key), Plate{std::move(texture), lettered.sale})
        .first->second;
}

std::optional<Rect> LegendsDreamcastShopLook::drawRow(ShopLookFrame& frame, const ShopLane& lane,
                                                      const ShopItem& item, usize row, s32 y,
                                                      u8 transparency, bool traded) {
    const auto seat = seatOf(lane);
    if (!seat) {
        return std::nullopt;
    }
    const s32 x = kColumnX[*seat];
    if (!wayOut(item)) {
        if (const Texture* const icon = frame.darkLegacy.art(item.texture)) {
            const f32 larger = static_cast<f32>(std::max(icon->width(), icon->height()));
            const f32 scale = larger > 0 ? static_cast<f32>(kRowIconSize) / larger : 1.0f;
            const f32 width = static_cast<f32>(icon->width()) * scale;
            const f32 height = static_cast<f32>(icon->height()) * scale;
            const auto box = static_cast<f32>(kRowIconSize);
            frame.canvas.draw(*icon,
                              Rect{static_cast<f32>(x + kRowIconX) + (box - width) / 2,
                                   static_cast<f32>(y + kRowIconY) + (box - height) / 2, width,
                                   height},
                              withTransparency(Color::white(), transparency));
        }
    }
    // The Dreamcast sells nothing back: only the row under the cursor tells what an owned
    // piece sells for, inside its own plate.
    const bool selling = !wayOut(item) && row == lane.cursor &&
                         ownsShopItem(lane.member.save, item) && sellableShopItem(item);
    const Plate& painted = plate(frame, item, traded, selling);
    // One picture faded as a whole, as the original blits its painted plates.
    frame.canvas.draw(*painted.texture,
                      Rect{static_cast<f32>(x), static_cast<f32>(y),
                           static_cast<f32>(PlateLettering::kWidth),
                           static_cast<f32>(PlateLettering::kHeight)},
                      withTransparency(Color::white(), transparency));
    if (!painted.sale) {
        return std::nullopt;
    }
    return Rect{static_cast<f32>(x) + painted.sale->x, static_cast<f32>(y) + painted.sale->y,
                painted.sale->width, painted.sale->height};
}

void LegendsDreamcastShopLook::drawRows(ShopLookFrame& frame, const ShopLookView& view,
                                        const ShopLane& lane, Lane& state, f32 ticks) {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const auto& items = view.session.catalog().items();
    const auto count = static_cast<s32>(items.size());
    const auto cursor = static_cast<s32>(lane.cursor);
    if (state.cursor != cursor) {
        const s32 before = state.cursor < 0 ? cursor : state.cursor;
        const auto& hovered = view.hovered[*seat];
        const bool pointed =
            hovered && hovered->action == ShopPointerAction::Buy && hovered->row == lane.cursor;
        const bool atOnce =
            state.cursor < 0 || movedAtOnce(items, lane, before, cursor, view.events, pointed);
        const s32 top = state.cursor < 0 ? std::clamp(cursor - kRowsShown / 2, 0,
                                                      std::max(count - kRowsShown, 0))
                                         : windowTop(state.top, before, cursor, count, atOnce);
        // The rows start where they stood and move to the window's new place; a jump puts
        // them there at once.
        state.scroll =
            atOnce ? 0.0f : state.scroll + static_cast<f32>((top - state.top) * kRowPitch);
        state.top = top;
        state.cursor = cursor;
    }
    const f32 step = kScrollPerTick * ticks;
    state.scroll = state.scroll > 0 ? std::max(state.scroll - step, 0.0f)
                                    : std::min(state.scroll + step, 0.0f);
    const auto rowY = [&](s32 row) {
        return static_cast<f32>(kFirstRowY + (row - state.top) * kRowPitch) + state.scroll;
    };
    for (s32 row = 0; row < count; ++row) {
        const f32 y = rowY(row);
        if (y < static_cast<f32>(kRowHiddenAbove) || y > static_cast<f32>(kRowHiddenBelow)) {
            continue;
        }
        const ShopItem& item = items[static_cast<usize>(row)];
        const bool available = lane.selectable(item);
        const u8 base = available ? u8{0} : kUnavailableTransparency;
        const u8 transparency = rowTransparency(y, base);
        if (transparency == 255) {
            continue;
        }
        const auto index = static_cast<usize>(row);
        const auto sale = drawRow(frame, lane, item, index, static_cast<s32>(y), transparency,
                                  rowTraded(lane, index));
        if (available && transparency == 0) {
            frame.controls.add(
                Rect{static_cast<f32>(kColumnX[*seat] + 8), y, 112, static_cast<f32>(kRowPitch)},
                {lane.member.player, lane.phase, ShopPointerAction::Buy, index},
                laneArea(lane.member.player));
            if (sale) {
                frame.controls.add(*sale,
                                   {lane.member.player, lane.phase, ShopPointerAction::Sell, index},
                                   laneArea(lane.member.player));
            }
        }
    }
    // The silver border waits while the rows move (8c1724cc), then goes to its row four rows
    // of the screen a tick, at once from afar.
    const f32 target = rowY(cursor) - static_cast<f32>(kCursorAbove);
    if (state.cursorY && state.scroll != 0) {
        return;
    }
    if (!state.cursorY || std::abs(*state.cursorY - target) > kCursorSnap) {
        state.cursorY = target;
    } else {
        const f32 move = kCursorPerTick * ticks;
        state.cursorY = *state.cursorY < target ? std::min(*state.cursorY + move, target)
                                                : std::max(*state.cursorY - move, target);
    }
}

void LegendsDreamcastShopLook::drawStats(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // The Dreamcast has no page of a character's growth: Dark Legacy's is lettered on the
    // column, in the tally's hand and at its lines' pitch, each word fitted beside its figure
    // or over it. The last row is Dark Legacy's most health, named so beside the play box's
    // health at the foot.
    constexpr std::array<std::string_view, 4> kWords{"shop.strength", "shop.armor", "shop.magic",
                                                     "shop.speed"};
    std::array<std::string, 5> words;
    for (usize i = 0; i < kWords.size(); ++i) {
        words.at(i) = capitals(frame.darkLegacy.words(kWords.at(i)));
    }
    words.back() = capitals(std::format("{} {}", frame.darkLegacy.words("shop.max"),
                                        frame.darkLegacy.words("shop.health")));
    const Measure measure = [this](std::string_view text, f32 scale) {
        return m_tally.text.measure(text, scale);
    };
    drawLevel(frame, lane, true);
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    const auto reveal = lane.statsRevealTicks();
    const f64 ticks = lane.phaseSeconds * 60;
    const bool promotion = lane.phase == ShopPhase::BeforeStats;
    const s32 left = kColumnX[*seat] + kTallyInset;
    const s32 lineHeight = m_tally.text.lineHeight(kTallyScale);
    s32 y = kGoldY;
    for (usize i = 0; i < words.size(); ++i) {
        const bool revealed = ticks > reveal.at(i) && (i < 4 || promotion);
        const bool changed = before.at(i) != after.at(i) && revealed;
        const Color ink =
            changed ? kSeatInk[static_cast<usize>(std::clamp(lane.member.save.color, 0, 3))]
                    : Color::white();
        const std::string figure = std::to_string(revealed ? after.at(i) : before.at(i));
        const StatsRowFit fit = fitStatsRow(measure, words.at(i), figure);
        m_tally.text.draw(frame.canvas, left,
                          y + (lineHeight - m_tally.text.lineHeight(fit.scale)) / 2, words.at(i),
                          TextStyle{fit.scale, ink});
        if (fit.ownLine) {
            y += kStatsPitch;
        }
        m_tally.text.draw(frame.canvas,
                          kValueRight[*seat] - m_tally.text.measure(figure, kTallyScale), y, figure,
                          TextStyle{kTallyScale, ink});
        y += kStatsPitch;
    }
    if (lane.statsReady()) {
        drawContinue(frame, lane, y + 8);
    }
}

void LegendsDreamcastShopLook::drawInventory(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // Nor has it a page of what a character carries: Dark Legacy's own, drawn into the
    // column's 112 units from its 128.
    const s32 x = kColumnX[*seat];
    for (const InventoryPiece& piece : lane.inventory.pieces(x)) {
        const Texture* const pixels = frame.darkLegacy.art(piece.texture);
        if (pixels == nullptr) {
            continue;
        }
        const auto width = static_cast<f32>(pixels->width()) * piece.size;
        const auto height = static_cast<f32>(pixels->height()) * piece.size;
        frame.canvas.draw(
            *pixels,
            inventoryArea(Rect{static_cast<f32>(piece.x), static_cast<f32>(piece.y), width, height},
                          x),
            Color::white().withAlpha(piece.opacity));
    }
    const TextPainter& lettering = frame.darkLegacy.lettering();
    for (const InventoryCount& count : lane.inventory.counts(x)) {
        const Rect place =
            inventoryArea(Rect{static_cast<f32>(count.x), static_cast<f32>(count.y), 0, 0}, x);
        const f32 scale = count.scale * kInventoryScale;
        const TextStyle style{scale, Color::white().withAlpha(count.opacity)};
        const std::string have = std::to_string(count.n);
        const auto countX = static_cast<s32>(place.x);
        const auto countY = static_cast<s32>(place.y);
        lettering.draw(frame.canvas, countX - lettering.measure(have, scale), countY, have, style);
        lettering.draw(frame.canvas, countX, countY, std::format("/{}", count.m), style);
    }
    if (lane.inventory.showsPrompt()) {
        drawContinue(frame, lane, kInventoryPromptY);
    }
}

void LegendsDreamcastShopLook::drawEmptyPanel(ShopLookFrame& frame, s32 seat) const {
    const auto column = static_cast<usize>(seat);
    const s32 x = kColumnX[column];
    picture(frame, std::format("S3_W{}", kColumnColours[column]), x, kStripY, kColumnWidth, 16);
    drawDreamcastPanelArt(frame.canvas, art(std::format("S4_W{}", kColumnColours[column])),
                          static_cast<f32>(x));
}

void LegendsDreamcastShopLook::drawFallenPanel(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // Mode 0 in the colour its player wears, and IN TOWER (FUN_8c0c16e0, state 14): nothing
    // more, neither name nor figures.
    const s32 x = kColumnX[*seat];
    const auto worn = static_cast<usize>(std::clamp(lane.member.save.color, 0, 3));
    picture(frame, std::format("S3_W{}", kColumnColours[worn]), x, kStripY, kColumnWidth, 16);
    drawDreamcastPanelArt(frame.canvas, art(std::format("S4_W{}", kColumnColours[worn])),
                          static_cast<f32>(x));
    m_small.text.draw(frame.canvas, -kColumnCentre[*seat], kInShopY,
                      frame.darkLegacy.words(LegendsDreamcastHudLayout::kInTowerText),
                      TextStyle{1.0f, kSeatInk[worn]});
}

void LegendsDreamcastShopLook::drawFinishedBox(ShopLookFrame& frame, const ShopLookView& view,
                                               const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // FUN_8c0c08a0's mode 2, which a seat done with the shop takes: the play box, its name
    // gone from the column's head (FUN_8c0c16e0, state 8).
    const auto& save = lane.member.save;
    const auto& inventory = save.progress().inventory;
    const auto worn = static_cast<usize>(std::clamp(save.color, 0, 3));
    const Texture* panel = m_panels[*seat];
    if (panel == nullptr) {
        panel = art(std::format("S4_W{}", kColumnColours[worn]));
    }
    drawDreamcastBoxBack(frame.canvas, m_box, *seat, panel);
    const LegendsDreamcastBoxFigures figures{.level = experienceLevel(save.experience()),
                                             .gold = save.gold,
                                             .health = save.health(),
                                             .keys = inventory.keys,
                                             .potions = static_cast<s32>(inventory.potions.size()),
                                             .potionKind = inventory.nextPotion(),
                                             .runes = save.progress().relics.runes,
                                             .color = save.color};
    drawDreamcastBoxNumbers(frame.canvas, m_box, *seat, figures);
    drawDreamcastBoxCarried(frame.canvas, m_box, *seat, figures);
    drawDreamcastBoxRunes(frame.canvas, m_box, *seat, figures);
    // IN SHOP (8c1256ac) centred, or after a boss's level "Congratulations!" (8c125690) from
    // the panel's left; a visit to the inventory alone opens no shop and says neither.
    const TextStyle ink{1.0f, kSeatInk[worn]};
    if (view.session.visit() == ShopVisit::Inventory) {
        return;
    }
    if (view.bossLevel) {
        m_small.text.draw(frame.canvas, kPanelX[*seat], kInShopY,
                          frame.darkLegacy.words("legends.dreamcast.shop.congratulations"), ink);
    } else {
        m_small.text.draw(frame.canvas, -kColumnCentre[*seat], kInShopY,
                          frame.darkLegacy.words("legends.dreamcast.shop.inShop"), ink);
    }
}

void LegendsDreamcastShopLook::drawPanel(ShopLookFrame& frame, const ShopLookView& view,
                                         const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const s32 x = kColumnX[*seat];
    const s32 panel = kPanelX[*seat];
    const auto& save = lane.member.save;
    const auto worn = static_cast<usize>(std::clamp(save.color, 0, 3));
    // The panel takes the colour its player wears (S4_SHOP_YEL, _BLU, _RED, _GREN).
    constexpr std::array<std::string_view, 4> kPanels{"S4_SHOP_YEL", "S4_SHOP_BLU", "S4_SHOP_RED",
                                                      "S4_SHOP_GREN"};
    picture(frame, std::format("S3_W{}", kColumnColours[worn]), x, kStripY, kColumnWidth, 16);
    drawDreamcastPanelArt(frame.canvas, art(kPanels[worn]), static_cast<f32>(x));
    if (const Texture* const banner = m_banners[*seat]) {
        frame.canvas.draw(*banner,
                          Rect{static_cast<f32>(x), static_cast<f32>(kBannerNameY),
                               static_cast<f32>(banner->width()),
                               static_cast<f32>(banner->height())},
                          Color::white());
    }
    const Color ink = kSeatInk[worn];
    // Strength, speed, armor and magic: the word, shimmering while the cursor is on its row
    // of the shop, and the figure.
    const auto figures = footFigures(lane);
    const auto& items = view.session.catalog().items();
    const s32 chosen = lane.phase == ShopPhase::Shopping && lane.cursor < items.size()
                           ? items[lane.cursor].type
                           : -1;
    const auto shimmer = static_cast<s32>(view.seconds * 30.0 / 4.0) % 7;
    for (usize stat = 0; stat < kStatWords.size(); ++stat) {
        const s32 frameIndex = chosen == kStatItemTypes[stat] ? shimmer : 0;
        picture(frame, std::format("{}{:02}", kStatWords[stat], frameIndex), panel + kStatWordX,
                kStatWordY[stat], 64, kStatWordHeight[stat]);
        const std::string figure = std::to_string(figures[stat]);
        m_stat.text.draw(frame.canvas, panel + kStatFigureRight - m_stat.text.measure(figure, 1.0f),
                         kStatFigureY[stat], figure, TextStyle{1.0f, ink});
    }
    const std::string health = std::to_string(save.health());
    m_score.text.draw(frame.canvas, panel + kHealthRight - m_score.text.measure(health, 1.0f),
                      kHealthY, health, TextStyle{1.0f, ink});
    const auto& inventory = save.progress().inventory;
    picture(frame, kKeyIcon, panel + 1, kKeyY, 16, 16);
    m_score.text.draw(frame.canvas, panel + kCountX, kKeyY, std::to_string(inventory.keys),
                      TextStyle{1.0f, ink});
    const auto kind = static_cast<usize>(std::clamp(inventory.nextPotion(), 0, 4));
    picture(frame, kPotionIcons[kind], panel + 1, kPotionY, 16, 16);
    m_score.text.draw(frame.canvas, panel + kCountX, kPotionY,
                      std::to_string(inventory.potions.size()), TextStyle{1.0f, ink});
}

void LegendsDreamcastShopLook::draw(ShopLookFrame& frame, const ShopLookView& view) {
    const f64 passed = m_drawn ? std::max(view.seconds - m_lastSeconds, 0.0) : 0.0;
    m_lastSeconds = view.seconds;
    std::ranges::copy(view.hovered, m_hovered.begin());
    m_drawn = true;
    const auto ticks = static_cast<f32>(passed * 60.0);
    const auto& lanes = view.session.lanes();

    // Farthest first, as the blits' depths order them: the arches (2.0), the piles (1.8 to
    // 1.6), the parchment (1.42, 1.40), its rows (1.2) and what masks them (1.1), the skull
    // border before the piles (1.025), the cursor (1.02), the panels (1.01), the hooded figure
    // (1.0), and the text over all.
    for (usize seat = 0; seat < kColumnX.size(); ++seat) {
        picture(frame, std::format("S1_{}2", kColumnColours[seat]), kColumnX[seat], kUpperTop,
                kColumnWidth, 256);
        picture(frame, std::format("S2_{}", kColumnColours[seat]), kColumnX[seat], kLowerTop,
                kColumnWidth, 64);
    }
    for (const ShopLane& lane : lanes) {
        const auto seat = seatOf(lane);
        if (!seat) {
            continue;
        }
        if (lane.phase == ShopPhase::Tally || lane.phase == ShopPhase::BeforeStats) {
            // The piles stand while the tally counts and after it, until the shop opens.
            constexpr std::array<std::string_view, 3> kPiles{"SHP_GOLD", "SHP_BONES", "SHP_EXP"};
            const LegendsTallyLines lines = tallyLines(lane.tally);
            for (usize pile = 0; pile < kPiles.size(); ++pile) {
                drawPile(frame, kPiles[pile], lane.member.player,
                         tallyPileRise(lines[pile].counted, pile));
            }
        } else if (lane.phase == ShopPhase::Shopping) {
            // The gold pile drops to the floor as the shop opens and climbs to the purse.
            Lane& state = m_lanes[*seat];
            state.goldPile = shopPileStep(state.goldPile.value_or(0.0f),
                                          tallyPileRise(lane.member.save.gold, 0), ticks);
            drawPile(frame, "SHP_GOLD", lane.member.player, *state.goldPile);
        }
    }
    for (const ShopLane& lane : lanes) {
        const auto seat = seatOf(lane);
        if (!seat || lane.phase != ShopPhase::Shopping) {
            continue;
        }
        const s32 x = kColumnX[*seat];
        picture(frame, "SHP_SCROLL_TOP", x, kUpperTop, kColumnWidth, 256);
        picture(frame, "SHP_SCROLL_BOT", x, kLowerTop, kColumnWidth, 64);
        drawRows(frame, view, lane, m_lanes[*seat], ticks);
        picture(frame, "SHP_SCROLL_TOPFLAP", x, kUpperTop, kColumnWidth, 128);
        picture(frame, "S3_LOWR_BORDR", x, kLowerTop, kColumnWidth, 64);
    }
    for (const s32 x : kColumnX) {
        picture(frame, "SHP_BORDER_BOT", x, kLowerTop, kColumnWidth, 64);
    }
    for (const ShopLane& lane : lanes) {
        const auto seat = seatOf(lane);
        if (seat && lane.phase == ShopPhase::Shopping && m_lanes[*seat].cursorY) {
            picture(frame, "SELECT_BOARDER", kColumnX[*seat],
                    static_cast<s32>(*m_lanes[*seat].cursorY), kColumnWidth, 64);
        }
    }
    std::array<const ShopLane*, 4> seated{};
    for (const ShopLane& lane : lanes) {
        if (const auto seat = seatOf(lane)) {
            seated[*seat] = &lane;
        }
    }
    for (usize seat = 0; seat < seated.size(); ++seat) {
        if (seated[seat] == nullptr) {
            drawEmptyPanel(frame, static_cast<s32>(seat));
            continue;
        }
        switch (footOf(*seated[seat])) {
        case Foot::Shop: drawPanel(frame, view, *seated[seat]); break;
        case Foot::Finished: drawFinishedBox(frame, view, *seated[seat]); break;
        case Foot::Fallen: drawFallenPanel(frame, *seated[seat]); break;
        }
    }
    // The purple middle pieces between the second and third columns, as in play (FUN_8c0ba600,
    // made as the shop opens), before the hooded figure.
    using Hud = LegendsDreamcastHudLayout;
    picture(frame, "S3_MID", Hud::kMiddleLeft, Hud::kMiddleStripTop, 64, 16);
    picture(frame, "S4_MID", Hud::kMiddleLeft, Hud::kMiddlePanelTop, 64, 64);
    picture(frame, "S1_MID_GHO", kCentreX, kUpperTop, 64, 256);
    picture(frame, "S2_MID_GHO", kCentreX, kLowerTop, 64, 64);

    for (const ShopLane& lane : lanes) {
        const auto seat = seatOf(lane);
        if (!seat) {
            continue;
        }
        Lane& state = m_lanes[*seat];
        switch (lane.phase) {
        case ShopPhase::Tally: drawTallyLines(frame, lane, view.seconds, state); break;
        case ShopPhase::Shopping: {
            // In the shop the gold line is the purse, and the level stands.
            drawLevel(frame, lane, true);
            drawCountLine(frame, *seat, kGoldY,
                          frame.darkLegacy.words("legends.dreamcast.shop.gold"),
                          std::to_string(lane.member.save.gold), Color::white());
            break;
        }
        case ShopPhase::BeforeStats:
        case ShopPhase::AfterStats: drawStats(frame, lane); break;
        case ShopPhase::Inventory: drawInventory(frame, lane); break;
        case ShopPhase::FinalStats:
        case ShopPhase::Done: break;
        }
        if (lane.phase != ShopPhase::Shopping) {
            state.cursor = -1;
            state.cursorY.reset();
            state.goldPile.reset();
        }
    }
    // "BUY POWERUPS" is typed out across the screen's middle, a letter every four ticks, while
    // every seat still in play shops and can buy something; its count waits while that does not
    // hold, and once typed it is gone for the visit (FUN_8c0d8c60).
    if (bannerWanted(lanes, view.session.catalog().items())) {
        const auto typed = static_cast<s64>(m_bannerTicks);
        m_bannerTicks += ticks;
        if (typed < kBannerTicks) {
            const std::string_view banner = frame.darkLegacy.words("legends.dreamcast.shop.banner");
            const auto letters = static_cast<usize>((typed >> 2) + 1);
            // Centred as the whole line would be, so that the letters do not slide as they come.
            const s32 left = m_large.text.leftEdge(-256, banner, 1.0f);
            m_large.text.draw(frame.canvas, left, kBannerY,
                              banner.substr(0, std::min(letters, banner.size())),
                              TextStyle{1.0f, Color::white()});
        }
    }
}

} // namespace gdl::game
