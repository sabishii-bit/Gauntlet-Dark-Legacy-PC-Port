#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/TextPainter.h"

#include "expansions/shared/hud/LegendsHudArt.h"
#include "game/shop/ShopLook.h"

namespace gdl::game {

/**
 * The Dreamcast game's tally and shop (1ST_READ.BIN's shop module, state 0x4014), as a look of
 * Dark Legacy's results and shop: its four arched columns with the hooded figure between them,
 * the piles rising behind the skull border, the tally lettered at the head of a column, the
 * parchment with its list of seven rows and silver cursor, and the stat panels at the foot.
 *
 * What is tallied, sold and pressed stays Dark Legacy's, so the look adapts where the games
 * differ. The Dreamcast's seventeen item plates have their names and prices painted in; Dark
 * Legacy's items and prices are lettered in the same hand instead, with their own pictures.
 * The Dreamcast has no word to continue on, no stats page and no inventory page: Dark Legacy's
 * are lettered on the column. Final Stats keep Dark Legacy's own look.
 */
class LegendsDreamcastShopLook final : public ShopLook {
public:
    static constexpr std::string_view kShopObjects = "shop/objects.rom";
    static constexpr std::string_view kShopTextures = "shop/textures.rom";
    static constexpr std::string_view kStaticObjects = "static/objects.rom";
    static constexpr std::string_view kStaticTextures = "static/textures.rom";
    static constexpr std::string_view kTallyFontFile = "fonts/initials_font.fnt"; ///< handle 7
    static constexpr std::string_view kLargeFontFile = "fonts/font32.fnt";        ///< handle 6
    static constexpr std::string_view kScoreFontFile = "fonts/score.fnt";         ///< handle 4
    static constexpr std::string_view kSmallFontFile = "fonts/8hi_fonts5.fnt";    ///< handle 1
    static constexpr std::string_view kStatFontFile = "fonts/shop_att9.fnt";      ///< handle 10
    /** The files of the Dreamcast extraction the look cannot be drawn without. */
    static constexpr std::array<std::string_view, 9> kRequiredFiles{
        kShopObjects,   kShopTextures,  kStaticObjects, kStaticTextures, kTallyFontFile,
        kLargeFontFile, kScoreFontFile, kSmallFontFile, kStatFontFile};

    /** Tables 8c14c088, 8c14c098 and 8c14c0a8: a seat's column, its middle and where its
     * tally's figures end; 8c14bbb8: its panel at the foot. */
    static constexpr std::array<s32, 4> kColumnX{0, 112, 288, 400};
    static constexpr std::array<s32, 4> kColumnCentre{56, 168, 344, 456};
    static constexpr std::array<s32, 4> kValueRight{106, 218, 394, 506};
    static constexpr std::array<s32, 4> kPanelX{8, 120, 296, 408};
    /** Table 8c14c0b8: the columns' art by seat, whatever colour its player wears. */
    static constexpr std::array<std::string_view, 4> kColumnColours{"YELO", "BLUE", "RED", "GREEN"};
    static constexpr s32 kColumnWidth = 128; ///< the art's; a column's content is 112 of it
    static constexpr s32 kUpperTop = 1;      ///< blits created at 383 of the bottom-up screen
    static constexpr s32 kLowerTop = 257;    ///< and at 127
    static constexpr s32 kCentreX = 224;     ///< the hooded figure (8c0d909c)
    /** A pile's top with nothing counted (63 of the bottom-up screen); it rises 256 rows. */
    static constexpr f32 kPileFloor = 321.0f;
    static constexpr f32 kPileRows = 256.0f;
    /** The counts at which the gold, bone and weapon piles stand whole (8c0d902c..903c). */
    static constexpr std::array<s32, 3> kPileMaxima{2000, 200, 2000};
    /** A count adds a sixtieth of its gain an update, but never less than these (FUN_8c0d9a00's
     * phases 0 to 2): gold, kills, experience. */
    static constexpr s32 kTallyFrames = 60;
    static constexpr std::array<s32, 3> kTallyLeastRate{10, 1, 2};
    /** The tally's lines (8c0d9942, 8c0d96fe, 8c0d97b6, 8c0d9876) at 0.45 (8c0d9bec). */
    static constexpr s32 kLevelY = 40;
    static constexpr s32 kGoldY = 54;
    static constexpr s32 kKillsY = 68;
    static constexpr s32 kExperienceY = 83;
    static constexpr s32 kTallyInset = 7;
    static constexpr f32 kTallyScale = 0.45f;
    static constexpr s32 kLevelBlinkTicks = 120; ///< FUN_8c0d9980
    /** The list (FUN_8c0d7fc0): rows 26 apart, seven of them resting from 93 down. */
    static constexpr s32 kRowPitch = 26;
    static constexpr s32 kFirstRowY = 93;
    static constexpr s32 kRowsShown = 7;
    static constexpr s32 kRowHiddenAbove = 68;
    static constexpr s32 kRowHiddenBelow = 274;
    static constexpr s32 kRowHeight = 32;
    static constexpr u8 kUnavailableTransparency = 160; ///< word 0xa0 at 8c0d815c
    static constexpr f32 kScrollPerTick = 2.0f;         ///< rows move two a tick
    static constexpr f32 kCursorPerTick = 4.0f;         ///< the border four (8c0d7dd0)
    static constexpr f32 kCursorSnap = 64.0f;           ///< and jumps past this (8c0d7e52)
    static constexpr s32 kCursorAbove = 5;              ///< it stands five over its row
    /** "BUY POWERUPS" (8c126c50) at the screen's middle, y 144, typed out over 120 ticks. */
    static constexpr s32 kBannerY = 144;
    static constexpr s32 kBannerTicks = 120;
    /** The panel at a column's foot (FUN_8c0c08a0's mode 5): its strip and its picture. */
    static constexpr s32 kStripY = 304;
    static constexpr s32 kPanelY = 320;
    static constexpr s32 kBannerNameY = 20;

    bool load(RenderDevice& device, const std::filesystem::path& root,
              DarkLegacyShopArt& darkLegacy, std::span<const PartyMember> party);

    std::string_view id() const override;
    Rect laneArea(s32 seat) const override;
    void draw(ShopLookFrame& frame, const ShopLookView& view) override;

    /** How much of a pile shows for `rows` of Dark Legacy's tally pile: none while that stands
     * at its first twenty rows, the Dreamcast's whole 256 at Dark Legacy's full 208. */
    static f32 pileRise(f32 rows);
    /** How far tally pile `pile` (gold, kills, experience) has risen with `counted` of it
     * counted: (min(counted, most) << 8) / most rows (FUN_8c0d93a0, 8c0d9420, 8c0d94a0). */
    static f32 tallyPileRise(s32 counted, usize pile);
    /** How long each of the tally's counts takes, in its updates, for gains `totals`: the gain
     * over its rate, one at the least. The look shares Dark Legacy's tally time out by these. */
    static std::array<f32, 3> tallyWeights(const std::array<s32, 3>& totals);
    /** A row's transparency at `y`, 0 to 255: `base` where it rests, fading out over a row's
     * pitch above the first resting place and below the last (8c0d80be to 8c0d8196). */
    static u8 rowTransparency(f32 y, u8 base);
    /** The row the window starts at after the cursor moved from `before` to `cursor` among
     * `count` rows with the window at `top` (8c0d8b2a to 8c0d8bf2). */
    static s32 windowTop(s32 top, s32 before, s32 cursor, s32 count);

private:
    struct Font {
        BitmapFont glyphs;
        TextPainter text;
    };
    /** What a seat's list remembers between frames. */
    struct Lane {
        s32 top = 0;                ///< the row its window starts at
        s32 cursor = -1;            ///< the cursor it last saw; -1 before any
        f32 scroll = 0;             ///< how far the rows stand from where the window puts them
        std::optional<f32> cursorY; ///< the silver border's place
        std::optional<f64> tallied; ///< when its tally was first seen whole
    };
    const Texture* art(std::string_view name) const { return m_art.find(name); }
    void loadFont(const std::filesystem::path& file, std::string_view name, s32 space,
                  std::string_view sheet, Font& font);
    void picture(ShopLookFrame& frame, std::string_view name, s32 x, s32 y, s32 width, s32 height,
                 Color color = Color::white()) const;
    void drawPile(ShopLookFrame& frame, std::string_view name, s32 seat, f32 rise) const;
    void drawTallyLines(ShopLookFrame& frame, const ShopLane& lane, f64 seconds, Lane& state) const;
    void drawLevel(ShopLookFrame& frame, const ShopLane& lane, bool shown) const;
    void drawContinue(ShopLookFrame& frame, const ShopLane& lane, s32 y) const;
    void drawRows(ShopLookFrame& frame, const ShopLookView& view, const ShopLane& lane, Lane& state,
                  f32 ticks) const;
    void drawRow(ShopLookFrame& frame, const ShopLane& lane, const ShopItem& item, s32 y,
                 u8 transparency, bool traded) const;
    void drawStats(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawInventory(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawPanel(ShopLookFrame& frame, const ShopLookView& view, const ShopLane& lane) const;
    void drawEmptyPanel(ShopLookFrame& frame, s32 seat) const;

    LegendsHudArt m_art;
    Font m_tally;
    Font m_large;
    Font m_score;
    Font m_small;
    Font m_stat;
    std::array<Lane, 4> m_lanes;
    std::array<const Texture*, 4> m_banners{}; ///< each seat's class name, where its bank has one
    std::optional<f64> m_bannerStarted;        ///< when every lane was first seen shopping
    /** What each seat's pointer rests on this frame. A row it rests on has the cursor already:
     * the scene moves the cursor to it. */
    std::array<std::optional<ShopPointerControl>, 4> m_hovered{};
    f64 m_lastSeconds = 0;
    bool m_drawn = false;
};

} // namespace gdl::game
