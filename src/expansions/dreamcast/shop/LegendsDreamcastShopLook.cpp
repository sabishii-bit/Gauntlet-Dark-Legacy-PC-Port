#include "expansions/dreamcast/shop/LegendsDreamcastShopLook.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Strings.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/hud/LegendsDreamcastHudLayout.h"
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
constexpr s32 kStatSpace = 9;
/** Table 8c14bb98: the ink of the figures at a column's foot, by the colour its player wears. */
constexpr std::array<Color, 4> kSeatInk{Color::rgba(255, 255, 128), Color::rgba(135, 206, 235),
                                        Color::rgba(255, 192, 224), Color::rgba(128, 255, 128)};
/** The plates' lettering: black edged with gold, and red on orange while a row is traded. */
constexpr Color kPlateInk = Color::rgba(16, 12, 8);
constexpr Color kPlateEdge = Color::rgba(214, 160, 44);
constexpr Color kTradedInk = Color::rgba(214, 28, 16);
constexpr Color kTradedEdge = Color::rgba(255, 150, 20);
/** Where a row's parts stand in its 128 columns, as the Dreamcast's plates lay theirs out. */
constexpr s32 kRowIconX = 12;
constexpr s32 kRowIconSize = 24;
constexpr s32 kRowTextX = 39;
constexpr s32 kRowRight = 99;
constexpr f32 kRowScale = 0.36f;
constexpr f32 kRowSmallScale = 0.3f;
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

/** The seat a lane is shown in, when it is one of the four. */
std::optional<usize> seatOf(const ShopLane& lane) {
    const s32 seat = lane.member.player;
    return seat >= 0 && seat < 4 ? std::optional{static_cast<usize>(seat)} : std::nullopt;
}

/** The tally's three counts as the Dreamcast shows them, in Dark Legacy's time. */
LegendsTallyLines tallyLines(const LevelTally& tally) {
    return legendsTallyLines(tally, LegendsDreamcastShopLook::tallyWeights(tally.results().totals));
}

/** Text with an edge of another colour, as the plates' lettering is drawn. */
void edged(Canvas& canvas, const TextPainter& text, s32 x, s32 y, std::string_view value, f32 scale,
           Color ink, Color edge) {
    const s32 left = text.leftEdge(x, value, scale);
    for (const auto& [dx, dy] :
         {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
        text.draw(canvas, left + dx, y + dy, value, TextStyle{scale, edge});
    }
    text.draw(canvas, left, y, value, TextStyle{scale, ink});
}

} // namespace

std::string_view LegendsDreamcastShopLook::id() const {
    return kLegendsDreamcastHudStyle;
}

f32 LegendsDreamcastShopLook::pileRise(f32 rows) {
    const f32 span = LevelTally::kMaxHeight - LevelTally::kInitialHeight;
    return std::clamp((rows - LevelTally::kInitialHeight) / span, 0.0f, 1.0f) * kPileRows;
}

f32 LegendsDreamcastShopLook::tallyPileRise(s32 counted, usize pile) {
    const s32 most = kPileMaxima.at(pile);
    return static_cast<f32>((std::clamp(counted, 0, most) << 8) / most);
}

std::array<f32, 3> LegendsDreamcastShopLook::tallyWeights(const std::array<s32, 3>& totals) {
    std::array<f32, 3> weights{};
    for (usize line = 0; line < weights.size(); ++line) {
        const s32 gain = std::max(totals[line], 0);
        const s32 rate = std::max(gain / kTallyFrames, kTallyLeastRate[line]);
        weights[line] = static_cast<f32>(std::max((gain + rate - 1) / rate, 1));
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

s32 LegendsDreamcastShopLook::windowTop(s32 top, s32 before, s32 cursor, s32 count) {
    const s32 last = std::max(count - kRowsShown, 0);
    if (std::abs(cursor - before) > 1) {
        // A wrap or a pick by the mouse: the window is put about the row at once.
        return std::clamp(cursor - kRowsShown / 2, 0, last);
    }
    if (cursor > before && before - top > 2 && top < last) {
        ++top;
    } else if (cursor < before && before - top <= 3 && top > 0) {
        --top;
    }
    const s32 row = cursor - top;
    if (row > kRowsShown - 1) {
        top += row - (kRowsShown - 1);
    } else if (row < 0) {
        top = cursor;
    }
    return std::clamp(top, 0, last);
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
    // The static set first, so that the shop set's pictures win a shared name.
    for (const auto& [objects, textures] :
         {std::pair{found[2], found[3]}, std::pair{found[0], found[1]}}) {
        for (const formats::LegendsMapTexture& picture :
             formats::decodeLegendsDreamcastTextures(readFile(objects), readFile(textures))) {
            if (!picture.external && !picture.image.pixels.empty() && !picture.name.empty()) {
                m_art.add(picture.name,
                          uploadHudTexture(device, picture.image.width, picture.image.height,
                                           picture.image.pixels));
            }
        }
    }
    loadFont(found[4], kTallyFontFile, kTallySpace, kTallySheet, m_tally);
    loadFont(found[5], kLargeFontFile, kLargeSpace, kLargeSheet, m_large);
    loadFont(found[6], kScoreFontFile, kScoreSpace, kScoreSheet, m_score);
    loadFont(found[7], kSmallFontFile, kSmallSpace, kSmallSheet, m_small);
    loadFont(found[8], kStatFontFile, kStatSpace, kStatSheet, m_stat);
    for (const std::string_view colour : kColumnColours) {
        for (const std::string& name :
             {std::format("S1_{}2", colour), std::format("S2_{}", colour)}) {
            if (art(name) == nullptr) {
                throw FormatError(std::format("the shop set has no {}", name));
            }
        }
    }
    for (const std::string_view name :
         {"SHP_GOLD", "SHP_BONES", "SHP_EXP", "SHP_SCROLL_TOP", "SHP_SCROLL_BOT",
          "SHP_SCROLL_TOPFLAP", "S3_LOWR_BORDR", "SHP_BORDER_BOT", "SELECT_BOARDER"}) {
        if (art(name) == nullptr) {
            throw FormatError(std::format("the shop set has no {}", name));
        }
    }
    // A seat's class name is in its own costume's bank (FUN_8c0c08a0); a class the Dreamcast
    // has none of goes without.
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
        } catch (const std::exception& error) {
            log::warn("Dreamcast shop: {}: {}; its name is left out", folder, error.what());
        }
    }
    return true;
}

Rect LegendsDreamcastShopLook::laneArea(s32 seat) const {
    const auto column = static_cast<usize>(std::clamp(seat, 0, 3));
    return {static_cast<f32>(kColumnX[column]), 0, static_cast<f32>(kColumnWidth),
            static_cast<f32>(kStripY)};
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
    const TextStyle style{kTallyScale, Color::white()};
    // Gold, then kills, then experience, each line shown from when its count begins.
    const LegendsTallyLines lines = tallyLines(lane.tally);
    for (usize pile = 0; pile < kWords.size(); ++pile) {
        if (!lines[pile].started) {
            continue;
        }
        const std::string figure = std::to_string(lines[pile].counted);
        m_tally.text.draw(frame.canvas, kColumnX[*seat] + kTallyInset, kLineY[pile],
                          frame.darkLegacy.words(kWords[pile]), style);
        m_tally.text.draw(frame.canvas,
                          kValueRight[*seat] - m_tally.text.measure(figure, kTallyScale),
                          kLineY[pile], figure, style);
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

void LegendsDreamcastShopLook::drawRow(ShopLookFrame& frame, const ShopLane& lane,
                                       const ShopItem& item, s32 y, u8 transparency,
                                       bool traded) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const s32 x = kColumnX[*seat];
    const Color ink = withTransparency(traded ? kTradedInk : kPlateInk, transparency);
    const Color edge = withTransparency(traded ? kTradedEdge : kPlateEdge, transparency);
    std::vector<std::string_view> lines;
    for (std::string_view rest = item.description; !rest.empty();) {
        const auto end = rest.find('\n');
        lines.push_back(rest.substr(0, end));
        if (end == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
    if (item.texture.empty() || item.price <= 0) {
        // The way out is a word alone, in the plate's middle.
        const std::string_view word = lines.empty() ? std::string_view{} : lines.front();
        edged(frame.canvas, m_large.text, -(x + kColumnWidth / 2),
              y + (kRowHeight - m_large.text.lineHeight(kRowScale)) / 2, word, kRowScale, ink,
              edge);
        return;
    }
    if (const Texture* const icon = frame.darkLegacy.art(item.texture)) {
        const f32 larger = static_cast<f32>(std::max(icon->width(), icon->height()));
        const f32 scale = larger > 0 ? static_cast<f32>(kRowIconSize) / larger : 1.0f;
        const f32 width = static_cast<f32>(icon->width()) * scale;
        const f32 height = static_cast<f32>(icon->height()) * scale;
        frame.canvas.draw(
            *icon,
            Rect{static_cast<f32>(x + kRowIconX) + (static_cast<f32>(kRowIconSize) - width) / 2,
                 static_cast<f32>(y) + (static_cast<f32>(kRowHeight) - height) / 2, width, height},
            withTransparency(Color::white(), transparency));
    }
    // The price to the right; under it what an owned one sells for.
    std::vector<std::string> prices{std::to_string(item.price)};
    if (ownsShopItem(lane.member.save, item)) {
        prices.push_back(
            std::format("{}{}", frame.darkLegacy.words("shop.sell"), item.price * 3 / 4));
    }
    const f32 priceScale = prices.size() > 1 ? kRowSmallScale : kRowScale;
    s32 priceWidth = 0;
    for (const std::string& price : prices) {
        priceWidth = std::max(priceWidth, m_large.text.measure(price, priceScale));
    }
    const s32 priceHeight = m_large.text.lineHeight(priceScale);
    s32 priceY = y + (kRowHeight - priceHeight * static_cast<s32>(prices.size())) / 2;
    for (const std::string& price : prices) {
        edged(frame.canvas, m_large.text, x + kRowRight - m_large.text.measure(price, priceScale),
              priceY, price, priceScale, ink, edge);
        priceY += priceHeight;
    }
    // The name in what room is left, on one line or two, shrunk to fit.
    f32 scale = lines.size() > 1 ? kRowSmallScale : kRowScale;
    const s32 room = std::max(kRowRight - kRowTextX - priceWidth - 3, 8);
    s32 widest = 0;
    for (const std::string_view line : lines) {
        widest = std::max(widest, m_large.text.measure(line, scale));
    }
    if (widest > room) {
        scale *= static_cast<f32>(room) / static_cast<f32>(widest);
    }
    const s32 lineHeight = m_large.text.lineHeight(scale);
    s32 lineY = y + (kRowHeight - lineHeight * static_cast<s32>(lines.size())) / 2;
    for (const std::string_view line : lines) {
        edged(frame.canvas, m_large.text, x + kRowTextX, lineY, line, scale, ink, edge);
        lineY += lineHeight;
    }
}

void LegendsDreamcastShopLook::drawRows(ShopLookFrame& frame, const ShopLookView& view,
                                        const ShopLane& lane, Lane& state, f32 ticks) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const auto& items = view.session.catalog().items();
    const auto count = static_cast<s32>(items.size());
    const auto cursor = static_cast<s32>(lane.cursor);
    if (state.cursor != cursor) {
        const s32 before = state.cursor < 0 ? cursor : state.cursor;
        const s32 top = state.cursor < 0 ? std::clamp(cursor - kRowsShown / 2, 0,
                                                      std::max(count - kRowsShown, 0))
                                         : windowTop(state.top, before, cursor, count);
        // The rows start where they stood and move to the window's new place; a jump puts
        // them there at once.
        state.scroll = std::abs(cursor - before) > 1 || state.cursor < 0
                           ? 0.0f
                           : state.scroll + static_cast<f32>((top - state.top) * kRowPitch);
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
        const bool traded = lane.flashTicks > 0 && static_cast<usize>(row) == lane.flashRow;
        drawRow(frame, lane, item, static_cast<s32>(y), transparency, traded);
        if (available && transparency == 0) {
            frame.controls.add(
                Rect{static_cast<f32>(kColumnX[*seat] + 8), y, 112, static_cast<f32>(kRowPitch)},
                {lane.member.player, lane.phase, ShopPointerAction::Buy, static_cast<usize>(row)},
                laneArea(lane.member.player));
        }
    }
    // The silver border goes to its row four rows of the screen a tick, at once from afar.
    const f32 target = rowY(cursor) - static_cast<f32>(kCursorAbove);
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
    // column, in the tally's hand and at its lines' pitch.
    constexpr std::array<std::string_view, 5> kWords{"shop.strength", "shop.armor", "shop.magic",
                                                     "shop.speed", "shop.health"};
    constexpr s32 kPitch = 14;
    drawLevel(frame, lane, true);
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    const auto reveal = lane.statsRevealTicks();
    const f64 ticks = lane.phaseSeconds * 60;
    const bool promotion = lane.phase == ShopPhase::BeforeStats;
    for (usize i = 0; i < kWords.size(); ++i) {
        const bool revealed = ticks > reveal[i] && (i < 4 || promotion);
        const bool changed = before[i] != after[i] && revealed;
        const TextStyle style{
            kTallyScale,
            changed ? kSeatInk[static_cast<usize>(std::clamp(lane.member.save.color, 0, 3))]
                    : Color::white()};
        const s32 y = kGoldY + static_cast<s32>(i) * kPitch;
        const std::string figure = std::to_string(revealed ? after[i] : before[i]);
        m_tally.text.draw(frame.canvas, kColumnX[*seat] + kTallyInset, y,
                          capitals(frame.darkLegacy.words(kWords[i])), style);
        m_tally.text.draw(frame.canvas,
                          kValueRight[*seat] - m_tally.text.measure(figure, kTallyScale), y, figure,
                          style);
    }
    if (lane.statsReady()) {
        drawContinue(frame, lane, kGoldY + static_cast<s32>(kWords.size()) * kPitch + 8);
    }
}

void LegendsDreamcastShopLook::drawInventory(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // Nor has it a page of what a character carries: Dark Legacy's own, on the column.
    const s32 x = kColumnX[*seat];
    for (const InventoryPiece& piece : lane.inventory.pieces(x)) {
        const Texture* const pixels = frame.darkLegacy.art(piece.texture);
        if (pixels == nullptr) {
            continue;
        }
        const auto width = static_cast<s32>(static_cast<f32>(pixels->width()) * piece.size);
        const auto height = static_cast<s32>(static_cast<f32>(pixels->height()) * piece.size);
        frame.canvas.draw(*pixels,
                          Rect{static_cast<f32>(piece.x), static_cast<f32>(piece.y),
                               static_cast<f32>(width), static_cast<f32>(height)},
                          Color::white().withAlpha(piece.opacity));
    }
    const TextPainter& lettering = frame.darkLegacy.lettering();
    for (const InventoryCount& count : lane.inventory.counts(x)) {
        const TextStyle style{count.scale, Color::white().withAlpha(count.opacity)};
        const std::string have = std::to_string(count.n);
        lettering.draw(frame.canvas, count.x - lettering.measure(have, count.scale), count.y, have,
                       style);
        lettering.draw(frame.canvas, count.x, count.y, std::format("/{}", count.m), style);
    }
    if (lane.inventory.showsPrompt()) {
        drawContinue(frame, lane, InventoryPanel::kPromptY);
    }
}

void LegendsDreamcastShopLook::drawEmptyPanel(ShopLookFrame& frame, s32 seat) const {
    const auto column = static_cast<usize>(seat);
    const s32 x = kColumnX[column];
    picture(frame, std::format("S3_W{}", kColumnColours[column]), x, kStripY, kColumnWidth, 16);
    picture(frame, std::format("S4_W{}", kColumnColours[column]), x, kPanelY, kColumnWidth, 64);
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
    picture(frame, kPanels[worn], x, kPanelY, kColumnWidth, 64);
    if (const Texture* const banner = m_banners[*seat]) {
        frame.canvas.draw(*banner,
                          Rect{static_cast<f32>(x), static_cast<f32>(kBannerNameY),
                               static_cast<f32>(banner->width()),
                               static_cast<f32>(banner->height())},
                          Color::white());
    }
    const Color ink = kSeatInk[worn];
    if (lane.phase == ShopPhase::Done) {
        // A seat done with the shop waits under these words (8c1256ac).
        m_small.text.draw(frame.canvas, -kColumnCentre[*seat], kInShopY,
                          frame.darkLegacy.words("legends.dreamcast.shop.inShop"),
                          TextStyle{1.0f, ink});
        return;
    }
    // Strength, speed, armor and magic: the word, shimmering while the cursor is on its row
    // of the shop, and the figure.
    const auto values = lane.statsValues(false); // strength, armor, magic, speed, health
    const std::array<s32, 4> figures{values[0], values[3], values[1], values[2]};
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
        if (!seatOf(lane)) {
            continue;
        }
        if (lane.phase == ShopPhase::Tally) {
            constexpr std::array<std::string_view, 3> kPiles{"SHP_GOLD", "SHP_BONES", "SHP_EXP"};
            const LegendsTallyLines lines = tallyLines(lane.tally);
            for (usize pile = 0; pile < kPiles.size(); ++pile) {
                drawPile(frame, kPiles[pile], lane.member.player,
                         tallyPileRise(lines[pile].counted, pile));
            }
        } else if (lane.phase == ShopPhase::Shopping) {
            if (const auto rows = view.session.shopPile(lane)) {
                drawPile(frame, "SHP_GOLD", lane.member.player, pileRise(*rows));
            }
        }
    }
    bool everyoneShops = !lanes.empty();
    for (const ShopLane& lane : lanes) {
        const auto seat = seatOf(lane);
        everyoneShops = everyoneShops && lane.phase == ShopPhase::Shopping;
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
        if (seated[seat] != nullptr) {
            drawPanel(frame, view, *seated[seat]);
        } else {
            drawEmptyPanel(frame, static_cast<s32>(seat));
        }
    }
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
            const TextStyle style{kTallyScale, Color::white()};
            const std::string gold = std::to_string(lane.member.save.gold);
            drawLevel(frame, lane, true);
            m_tally.text.draw(frame.canvas, kColumnX[*seat] + kTallyInset, kGoldY,
                              frame.darkLegacy.words("legends.dreamcast.shop.gold"), style);
            m_tally.text.draw(frame.canvas,
                              kValueRight[*seat] - m_tally.text.measure(gold, kTallyScale), kGoldY,
                              gold, style);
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
        }
    }
    // "BUY POWERUPS" is typed out across the screen's middle, a letter every four ticks, once
    // every seat in play is shopping, and is gone when the last is typed.
    if (!everyoneShops) {
        m_bannerStarted.reset();
    } else {
        if (!m_bannerStarted) {
            m_bannerStarted = view.seconds;
        }
        const auto typed = static_cast<s64>((view.seconds - *m_bannerStarted) * 60.0);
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
