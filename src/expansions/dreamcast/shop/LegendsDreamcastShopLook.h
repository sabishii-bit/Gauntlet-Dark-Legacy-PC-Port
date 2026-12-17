#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/TextPainter.h"

#include "expansions/dreamcast/hud/LegendsDreamcastPlayerBox.h"
#include "expansions/dreamcast/shop/LegendsDreamcastPlateInk.h"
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
 * Legacy's items and prices are painted onto plates of their own in the same hand and inks,
 * with their own pictures.
 * The Dreamcast has no word to continue on, no stats page and no inventory page: Dark Legacy's
 * are lettered on the column. A seat that has left the shop shows its play box at the foot, as a
 * Dreamcast seat does once its shopping is over. Final Stats keep Dark Legacy's own look.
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
    /** Where a row's lettering stands on its plate, as the shop set's plates paint theirs: the
     * picture in a 20-unit square from (12, 6), the name from 34 in FONT32's capitals, three
     * units short of the price, and the price in the score font's figures squeezed to the
     * plates' 6 across and 15 down, from row 6 to the key's right edge at 96. */
    static constexpr s32 kRowIconX = 12;
    static constexpr s32 kRowIconY = 6;
    static constexpr s32 kRowIconSize = 20;
    static constexpr f32 kRowNameX = 34;
    static constexpr f32 kRowRight = 96;
    static constexpr f32 kRowNameGap = 3;
    static constexpr f32 kRowPriceY = 6;
    static constexpr f32 kPriceAcross = 0.75f;
    static constexpr f32 kPriceHeight = 15;
    /** FONT32's capitals fill its cells' rows 1 to 25. */
    static constexpr f32 kCapitalTop = 1;
    static constexpr f32 kCapitalBottom = 25;
    /** A name's lines: their size and where each one's capitals begin, for one, two or three
     * lines (SHP_POTION's 10-unit capitals, SHP_REFLECTSHLD's two lines 10 apart). */
    struct NameLines {
        f32 scale = 0;
        std::array<f32, 3> tops{};
    };
    static constexpr std::array<NameLines, 3> kNameLines{{
        {.scale = 0.40f, .tops = {8.6f, 0, 0}},
        {.scale = 0.38f, .tops = {3.6f, 13.6f, 0}},
        {.scale = 0.28f, .tops = {3.0f, 10.5f, 18.0f}},
    }};
    /** A name is squeezed across no further than this, and smaller past it; one of the
     * catalog's two-line names goes on one line squeezed no further than kNameJoinSqueeze, and
     * a one-line name with a space is broken in two before it is squeezed past
     * kNameBreakSqueeze. */
    static constexpr f32 kLeastSqueeze = 0.55f;
    static constexpr f32 kNameJoinSqueeze = 0.62f;
    static constexpr f32 kNameBreakSqueeze = 0.55f;
    /** A name line that beside the full price would be lettered under this share of its lines'
     * size raises the price to the sale's upper figure, giving the lines under that figure the
     * plate's width to kRowRight. */
    static constexpr f32 kLeastLegible = 0.75f;
    /** The way out as SHP_EXIT letters it: capitals 8 high from row 6, within 25 units about
     * x 56, on a filled pad from (41, 4) to (72, 17) half a unit into its outer ring. */
    static constexpr f32 kExitCentre = 56;
    static constexpr f32 kExitTop = 6;
    static constexpr f32 kExitScale = 0.33f;
    static constexpr f32 kExitWidth = 25;
    static constexpr Rect kExitPad{41, 4, 31, 13};
    static constexpr f32 kExitPadReach = 1.5f;
    /** An owned row under the cursor that can be sold back: its price over what it sells for,
     * each 10 high and 0.48 across, from rows 3 and 14, the sale's mark in 8hi_fonts5 10 high
     * half a unit before its figure. */
    static constexpr f32 kSaleFigureHeight = 10;
    static constexpr f32 kSaleAcross = 0.48f;
    static constexpr f32 kSaleMarkAcross = 1.0f;
    static constexpr f32 kSaleBuyTop = 3;
    static constexpr f32 kSaleTop = 14;
    static constexpr f32 kSaleMarkGap = 0.5f;
    /** The plates' inks, as SHP_KEY's and the other plates measure: dark brown on a pad of dark
     * amber a unit about it and lighter amber to 1.8 units; bought (the _ACT plates), red on a
     * glow out to 3.6 units. */
    static constexpr Color kPlateInk = Color::rgba(36, 20, 0);
    static constexpr std::array<PlateRing, 2> kPlateRings{
        {{.reach = 1.0f, .color = Color::rgba(171, 101, 1)},
         {.reach = 1.8f, .color = Color::rgba(195, 120, 2)}}};
    static constexpr Color kTradedInk = Color::rgba(185, 13, 2);
    static constexpr std::array<PlateRing, 4> kTradedRings{
        {{.reach = 1.0f, .color = Color::rgba(195, 63, 10)},
         {.reach = 2.0f, .color = Color::rgba(202, 93, 1)},
         {.reach = 3.0f, .color = Color::rgba(202, 100, 1)},
         {.reach = 3.6f, .color = Color::rgba(204, 108, 1)}}};
    static constexpr u8 kUnavailableTransparency = 160; ///< word 0xa0 at 8c0d815c
    static constexpr f32 kScrollPerTick = 2.0f;         ///< rows move two a tick
    static constexpr f32 kCursorPerTick = 4.0f;         ///< the border four (8c0d7dd0)
    static constexpr f32 kCursorSnap = 64.0f;           ///< and jumps past this (8c0d7e52)
    static constexpr s32 kCursorAbove = 5;              ///< it stands five over its row
    /** A bought row shows its _ACT plate for eight ticks (8c0d8a66). */
    static constexpr s32 kTradeFlashTicks = 8;
    /** In the shop the gold pile climbs from the floor to the purse two rows a tick, and sinks
     * with it (FUN_8c0d7ca0). */
    static constexpr f32 kShopPilePerTick = 2.0f;
    /** "BUY POWERUPS" (8c126c50) at the screen's middle, y 144, typed out over 120 ticks. */
    static constexpr s32 kBannerY = 144;
    static constexpr s32 kBannerTicks = 120;
    /** The strip over the panel at a column's foot (FUN_8c0c08a0's mode 5); the panel under it
     * is drawn as the HUD draws its own (drawDreamcastPanelArt). */
    static constexpr s32 kStripY = 304;
    static constexpr s32 kBannerNameY = 20;
    /** The port's stats page: a word fitted in the room its figure leaves, four units short of
     * it, and the figure on a line of its own when the word would be smaller than this. */
    static constexpr s32 kStatsPitch = 14;
    static constexpr s32 kStatsGap = 4;
    static constexpr f32 kLeastStatsScale = 0.3f;
    /** The port's inventory page: Dark Legacy's 128-wide lane in the column's 112, and its word
     * to continue over the skull border. */
    static constexpr f32 kInventoryScale = 112.0f / 128.0f;
    static constexpr s32 kInventoryPromptY = 236;

    /** What a seat's column shows at its foot (FUN_8c0c08a0's modes): the shop's stat panel
     * while it tallies and shops, the play box (mode 2) once it has left the shop, and the
     * plain coloured panel for a fallen player (mode 0). */
    enum class Foot : u8 { Shop, Finished, Fallen };
    /** How wide `text` is at `scale`, by the font a caller measures with. */
    using Measure = std::function<s32(std::string_view text, f32 scale)>;
    /** How a stats row's word stands: its size, and whether the figure takes the next line. */
    struct StatsRowFit {
        f32 scale = kTallyScale;
        bool ownLine = false;
    };
    /** The fonts a plate is lettered in: FONT32, the score font's figures and 8hi_fonts5, which
     * has the marks FONT32 lacks. */
    struct PlateFonts {
        const PlateFont& large;
        const PlateFont& score;
        const PlateFont& small;
    };
    /** What a row's plate says: its name as the catalog gives it, its price (none for the way
     * out), and for a row being sold from, the sale's mark and figure. */
    struct PlateText {
        std::string_view name;
        s32 price = 0;
        bool wayOut = false;
        std::string_view saleMark;
        std::optional<s32> sale;
    };
    /** A row's lettering, where on its plate its price stands (nothing for the way out), and
     * where the sale's mark and figure stand, if it has one. */
    struct RowPlate {
        PlateLettering lettering;
        Rect price;
        std::optional<Rect> sale;
    };

    bool load(RenderDevice& device, const std::filesystem::path& root,
              DarkLegacyShopArt& darkLegacy, std::span<const PartyMember> party);

    std::string_view id() const override;
    Rect laneArea(s32 seat) const override;
    void draw(ShopLookFrame& frame, const ShopLookView& view) override;
    /** Whether seat `seat`'s rows still glide to where its window puts them: the original
     * ignores a seat's presses while they do (FUN_8c0d7fc0, 8c1724bc[seat]). */
    bool rowsMoving(s32 seat) const noexcept override;
    void beginVisit() override;

    static Foot footOf(const ShopLane& lane);
    /** How far tally pile `pile` (gold, kills, experience) has risen with `counted` of it
     * counted: (min(counted, most) << 8) / most rows (FUN_8c0d93a0, 8c0d9420, 8c0d94a0). */
    static f32 tallyPileRise(s32 counted, usize pile);
    /** What each of the tally's counts adds an update for gains `totals`, which it adds before
     * it is first drawn (FUN_8c0d9a00 sets the rate, then counts, then draws). */
    static std::array<s32, 3> tallyRates(const std::array<s32, 3>& totals);
    /** How long each of the tally's counts takes, in its updates, for gains `totals`: the gain
     * over its rate, one at the least. The look shares Dark Legacy's tally time out by these. */
    static std::array<f32, 3> tallyWeights(const std::array<s32, 3>& totals);
    /** A row's transparency at `y`, 0 to 255: `base` where it rests, fading out over a row's
     * pitch above the first resting place and below the last (8c0d80be to 8c0d8196). */
    static u8 rowTransparency(f32 y, u8 base);
    /** The row the window starts at after the cursor moved from `before` to `cursor` among
     * `count` rows with the window at `top`: a row at a time (8c0d8b2a to 8c0d8bf2), or put
     * about the row at once for a move made `atOnce`. */
    static s32 windowTop(s32 top, s32 before, s32 cursor, s32 count, bool atOnce);
    /** Whether the cursor's move from `before` to `cursor` among `items` jumped, by the cues
     * `events` given since the last frame: a wrap (a cue against the move), a Start (a move
     * without a cue or a trade) or a mouse's pick (`pointed`) past a row `lane` could stop on.
     * A press glides over whatever rows it passed. */
    static bool movedAtOnce(std::span<const ShopItem> items, const ShopLane& lane, s32 before,
                            s32 cursor, std::span<const ShopEvent> events, bool pointed);
    /** The figures a seat's shop panel shows, strength, speed, armor and magic: those it came in
     * with while it tallies, and on the promotion page each as the page reveals it. */
    static std::array<s32, 4> footFigures(const ShopLane& lane);
    /** Whether row `row` shows the plate it shows as it is bought. */
    static bool rowTraded(const ShopLane& lane, usize row);
    /** The gold pile shown `shown` high, moved toward `target` over `ticks`. */
    static f32 shopPileStep(f32 shown, f32 target, f32 ticks);
    /** Whether "BUY POWERUPS" is typed (FUN_8c0d9a00's flag): every seat still in play, not
     * fallen and not done with the shop, is shopping and can buy something; at least one is. */
    static bool bannerWanted(std::span<const ShopLane> lanes, std::span<const ShopItem> items);
    /** The size of a column's word `word` beside its figure `figure`: the tally's own, or
     * smaller where it would come within kStatsGap of the figure. */
    static f32 wordScale(const Measure& measure, std::string_view word, std::string_view figure);
    /** How a stats row's word `word` stands beside its figure `figure` in a column. */
    static StatsRowFit fitStatsRow(const Measure& measure, std::string_view word,
                                   std::string_view figure);
    /** Area `area` of Dark Legacy's inventory lane drawn in the column from `columnX`. */
    static Rect inventoryArea(const Rect& area, s32 columnX);
    /** A row's name as lettered on its plate: the catalog's lines, trimmed; a name of several
     * on one line when it fits `room` squeezed no further than kNameJoinSqueeze, and a long
     * one-line name broken at its middle space when it would be squeezed past
     * kNameBreakSqueeze. `measure` is asked at the one-line size. */
    static std::vector<std::string> nameLines(std::string_view description, const Measure& measure,
                                              f32 room);
    /** Letters `text` on a row's plate in `fonts`, in plate units: the price at the plate's
     * right, the name in capitals between the picture and the price, or the way out's word
     * alone on its pad. */
    static RowPlate letterRow(const PlateFonts& fonts, const PlateText& text);

private:
    struct Font {
        BitmapFont glyphs;
        TextPainter text;
    };
    /** What a seat's list remembers between frames. */
    struct Lane {
        s32 top = 0;                 ///< the row its window starts at
        s32 cursor = -1;             ///< the cursor it last saw; -1 before any
        f32 scroll = 0;              ///< how far the rows stand from where the window puts them
        std::optional<f32> cursorY;  ///< the silver border's place
        std::optional<f32> goldPile; ///< the shop's gold pile, from its first frame shopping
        std::optional<f64> tallied;  ///< when its tally was first seen whole
    };
    const Texture* art(std::string_view name) const { return m_art.find(name); }
    void loadFont(const std::filesystem::path& file, std::string_view name, s32 space,
                  std::string_view sheet, Font& font);
    void picture(ShopLookFrame& frame, std::string_view name, s32 x, s32 y, s32 width, s32 height,
                 Color color = Color::white()) const;
    void drawPile(ShopLookFrame& frame, std::string_view name, s32 seat, f32 rise) const;
    /** A count's line in seat `seat`'s column: its word from the column's inset, smaller where
     * it would meet the figure, and the figure to the column's edge. */
    void drawCountLine(ShopLookFrame& frame, usize seat, s32 y, std::string_view word,
                       std::string_view figure, Color ink) const;
    void drawTallyLines(ShopLookFrame& frame, const ShopLane& lane, f64 seconds, Lane& state) const;
    void drawLevel(ShopLookFrame& frame, const ShopLane& lane, bool shown) const;
    void drawContinue(ShopLookFrame& frame, const ShopLane& lane, s32 y) const;
    /** A row's painted plate, made the first time it is shown. */
    struct Plate {
        std::unique_ptr<Texture> texture;
        std::optional<Rect> sale;
    };
    /** What tells one plate from another. */
    struct PlateKey {
        std::string name;
        s32 price = 0;
        bool traded = false;
        bool selling = false;
        bool operator<(const PlateKey& other) const {
            return std::tie(name, price, traded, selling) <
                   std::tie(other.name, other.price, other.traded, other.selling);
        }
    };
    void drawRows(ShopLookFrame& frame, const ShopLookView& view, const ShopLane& lane, Lane& state,
                  f32 ticks);
    /** Draws row `row`; where its sale's mark and figure stand, when it shows them. */
    std::optional<Rect> drawRow(ShopLookFrame& frame, const ShopLane& lane, const ShopItem& item,
                                usize row, s32 y, u8 transparency, bool traded);
    const Plate& plate(ShopLookFrame& frame, const ShopItem& item, bool traded, bool selling);
    void drawStats(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawInventory(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawPanel(ShopLookFrame& frame, const ShopLookView& view, const ShopLane& lane) const;
    void drawFinishedBox(ShopLookFrame& frame, const ShopLookView& view,
                         const ShopLane& lane) const;
    void drawFallenPanel(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawEmptyPanel(ShopLookFrame& frame, s32 seat) const;

    LegendsHudArt m_art;
    Font m_tally;
    Font m_large;
    Font m_score;
    Font m_small;
    Font m_stat;
    PlateFont m_largeInk; ///< the coverage of FONT32's, the score font's and 8hi_fonts5's sheets
    PlateFont m_scoreInk;
    PlateFont m_smallInk;
    std::map<PlateKey, Plate> m_plates;
    std::array<Lane, 4> m_lanes;
    std::array<const Texture*, 4> m_banners{}; ///< each seat's class name, where its bank has one
    std::array<const Texture*, 4> m_panels{};  ///< each seat's BTMBK_<colour>, from the same bank
    LegendsDreamcastBoxArt m_box;              ///< the play box a seat shows once done shopping
    f64 m_bannerTicks = 0;                     ///< how long "BUY POWERUPS" has been wanted
    /** What each seat's pointer rests on this frame. A row it rests on has the cursor already:
     * the scene moves the cursor to it. */
    std::array<std::optional<ShopPointerControl>, 4> m_hovered{};
    f64 m_lastSeconds = 0;
    bool m_drawn = false;
};

} // namespace gdl::game
