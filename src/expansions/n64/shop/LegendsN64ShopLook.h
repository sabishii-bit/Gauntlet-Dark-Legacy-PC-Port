#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/TextPainter.h"

#include "expansions/shared/hud/LegendsHudArt.h"
#include "game/shop/ShopLook.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {

/**
 * The N64 game's tally and shop panels (Transitions.bin's screens 0x28 and 0x15), as a look of
 * Dark Legacy's results and shop. Each seat has a panel 104 by 170 of the N64's 416x220 frame,
 * a piece of the night picture of the tower inside a border that pulses. The tally is "You /
 * Live!" over a line that counts, with the gold, skull and weapon heaps rising from the
 * panel's foot and their figures under it; the shop is a parchment that shows one item at a
 * time between its Sell and Buy arrows.
 *
 * Under the panels game.bin's HUD strip shows each seat's empty panel throughout, and a seat
 * done waits on its class portrait.
 *
 * What is tallied, bought and sold stays Dark Legacy's. The N64 reaches its shop from Sumner;
 * here its parchment shows the row Dark Legacy's cursor is on, and on Dark Legacy's way out the
 * N64's "Save and Return" prompt. Right buys and left sells one of the item shown, a press at a
 * time, as the N64's arrows do; the prompts for its other controls are left off. It has no stats
 * or inventory page: Dark Legacy's are lettered on the parchment and the panel.
 */
class LegendsN64ShopLook final : public ShopLook {
public:
    static constexpr std::string_view kColumnBank = "column/objects.wad";
    static constexpr std::string_view kPileBank = "char_select/objects.wad";
    static constexpr std::string_view kShopBank = "shop/objects.wad";
    static constexpr std::string_view kHudBank = "hud/objects.wad";
    static constexpr std::string_view kSmallFontFile = "Font/4x6font.fnt"; ///< font 2
    static constexpr std::string_view kNameFontFile = "Font/glfm3.fnt";    ///< font 5
    static constexpr std::string_view kTitleFontFile = "Font/bigfont.fnt"; ///< font 8
    /** The files of the N64 extraction the look cannot be drawn without. */
    static constexpr std::array<std::string_view, 7> kRequiredFiles{
        kColumnBank, kPileBank, kShopBank, kHudBank, kSmallFontFile, kNameFontFile, kTitleFontFile};

    /** A seat's panel: p * 104 across the frame (FUN_e081729c), the picture 170 rows high. */
    static constexpr s32 kPanelWidth = 104;
    static constexpr s32 kPanelHeight = 170;
    /** The heaps' caps stand at row 154 with nothing counted and rise by these (the meters'
     * actions at e080bfd8, e080c040 and e080c094): gold, skulls, experience. */
    static constexpr s32 kMeterY = 154;
    static constexpr std::array<s32, 3> kMeterReach{104, 93, 87};
    static constexpr s32 kMeterRows = 16;
    /** The counts at which the gold, skull and weapon meters stand full (e081b6f4, e081b708,
     * e081b71c), and the meter's climb a tick (the meters' step byte +0x18). */
    static constexpr std::array<s32, 3> kMeterMaxima{1000, 500, 5000};
    static constexpr s32 kMeterStep = 2;
    /** The border's pulse (FUN_e080fe78): 48 steps, eight of them a flash; about 22.35 steps a
     * second by the console's counter. */
    static constexpr s32 kPulseSteps = 48;
    static constexpr s32 kPulseFlash = 8;
    static constexpr f64 kPulseStepsPerSecond = 46875000.0 / 2097152.0;
    /** How long a pressed arrow or a traded item's arrow stays lit, in thirtieths (e0812e68). */
    static constexpr s32 kFlashTicks = 7;
    /** The widest name the N64's shop letters (Electric Amulet in font 2): a wider one is drawn
     * at the font's own smaller scales, 0.5 + n / 128 (FUN_e080e350), and past half size on two
     * lines. */
    static constexpr s32 kNameWidth = 87;
    static constexpr f32 kLeastNameScale = 0.5f;
    static constexpr s32 kNameScaleSteps = 128;
    /** The name box: the font's H in rows, less one, and a row over and under (FUN_e0801894). */
    static constexpr s32 kNameBoxMargin = 2;

    /** An item's name as the parchment letters it. */
    struct NameFit {
        std::vector<std::string> lines; ///< one, or two past half size
        f32 scaleX = 1;
        f32 scaleY = 1;
    };
    using Measure = std::function<s32(std::string_view)>;

    bool load(RenderDevice& device, const std::filesystem::path& root,
              DarkLegacyShopArt& darkLegacy, std::span<const PartyMember> party);

    std::string_view id() const override;
    Rect laneArea(s32 seat) const override;
    void draw(ShopLookFrame& frame, const ShopLookView& view) override;
    /** The N64's shop buys one with right and sells one with left, a press at a time, keeping
     * the item shown (action e0806e44, FUN_e0812d2c). */
    bool tradesSideways() const noexcept override { return true; }

    /** A border piece's transparency at pulse step `step`: `seat`'s, in column 0 (left) or 1,
     * row 0 (top), 1 (edge) or 2 (bottom). It rests at 0x80 and flashes to clear of it. */
    static u8 borderTransparency(s64 step, s32 seat, s32 column, s32 row);
    /** How far a heap has risen for meter value `value` of 255: value * reach / 255. */
    static s32 meterRise(s32 value, s32 reach);
    /** Each meter's goal, 0 to 255, for gains `totals`: trunc(total / maximum * 255), at most
     * 255 (FUN_e0814f00); nothing gained stays flat. */
    static std::array<s32, 3> meterTargets(const std::array<s32, 3>& totals);
    /** How long each count takes, in ticks: its goal in steps of two, one at the least. The look
     * shares Dark Legacy's tally time out by these. */
    static std::array<f32, 3> tallyWeights(const std::array<s32, 3>& totals);
    /** The meter value `fraction` of the way to `target`, climbing in steps of two to at most
     * 255, as the meter rises a tick at a time. */
    static s32 meterValue(s32 target, f32 fraction);
    /** A row's name on one line in capitals: its lines trimmed and joined by a space, or by none
     * beside a hyphen at a line's end, so "Hand|-of-|Death" reads HAND-OF-DEATH. */
    static std::string nameLine(std::string_view description);
    /** The scale a name `width` units wide at full size is lettered at: whole within kNameWidth,
     * else the largest of the font's steps that fits; under kLeastNameScale when none does. */
    static f32 nameScale(s32 width);
    /** How `description` is lettered within kNameWidth, measured at full size by `measure`: on
     * one line, shrunk as nameScale says, else on two (Dark Legacy's own lines, or halves at a
     * space) at half size, squeezed across further where a line is wider still. */
    static NameFit fitName(std::string_view description, const Measure& measure);
    /** The left end of a line `width` wide centred on `anchor`, half its width rounded
     * (FUN_e080e350). */
    static s32 centredLeft(s32 anchor, f32 width);
    /** `color` as the N64 writes text: five bits a channel, each read back shifted up three
     * (FUN_e0814b9c, FUN_e00180e0). */
    static Color fiveBit(Color color);
    /** The tally's running line's ink for heap `heap`: from white to the heap's colour as
     * `counted` of `total` is counted, the colour itself for nothing to count (FUN_e0814a38). */
    static Color runningInk(usize heap, s32 total, s32 counted);
    /** The waiting panel's glow in costume colour `colour` (yellow, blue, red, green) from
     * face_glow's I8 texels `intensity`, RGBA with R = G = B = A: the env colour mixed toward
     * the prim by the intensity, as clear as the intensity is faint. game.bin's blitter
     * (FUN_e0015438) draws an I texture with the sprite flag 0x10 that FUN_e080dfb0 sets on it
     * by (PRIM - ENV) * TEX0 + ENV, alpha PRIM_A * TEX0, blended over what is under it. */
    static std::vector<u8> glowPixels(std::span<const u8> intensity, s32 colour);
    /** A tally row's transparency: opaque before its count and after, fading in as it counts
     * (FUN_e0814b9c). */
    static u8 rowTransparency(s32 total, s32 counted, bool counting);

private:
    struct Font {
        BitmapFont glyphs;
        std::unique_ptr<Texture> sheet;
        TextPainter text;
    };
    /** What a seat's shop remembers between frames. */
    struct Lane {
        s32 moved = 0;                           ///< which arrow its last press lit: -1 up, 1 down
        std::optional<f64> movedAt;              ///< when
        ShopResult traded = ShopResult::Invalid; ///< its last trade, Bought or Sold
        std::optional<f64> tradedAt;             ///< when
    };
    const Texture* art(std::string_view name) const { return m_art.find(name); }
    void loadBank(RenderDevice& device, const std::filesystem::path& file, std::string_view bank,
                  std::string_view prefix);
    static void loadFont(RenderDevice& device, const std::filesystem::path& file,
                         std::string_view name, Font& font);
    void picture(ShopLookFrame& frame, std::string_view name, f32 x, f32 y, u8 transparency = 0,
                 bool mirrored = false) const;
    void drawBorder(ShopLookFrame& frame, s32 seat, s64 step) const;
    void drawParchment(ShopLookFrame& frame, s32 seat) const;
    void drawHeaps(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawTally(ShopLookFrame& frame, const ShopLane& lane) const;
    /** The shop's pictures, or with `lettering` its words over them. */
    void drawShop(ShopLookFrame& frame, const ShopLookView& view, const ShopLane& lane,
                  const Lane& state, bool lettering) const;
    void drawStats(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawExit(ShopLookFrame& frame, const ShopLane& lane) const;
    /** The N64's way out of its shop, A and "Save and Return", on Dark Legacy's EXIT row. */
    void drawWayOut(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawName(ShopLookFrame& frame, s32 x, const ShopItem& item) const;
    /** A seat done: its class portrait over the glow of its colour (screen 0x21). */
    void drawWaiting(ShopLookFrame& frame, const ShopLane& lane) const;
    void drawStrip(ShopLookFrame& frame, const std::array<const ShopLane*, 4>& seated) const;
    void drawInventory(ShopLookFrame& frame, const ShopLane& lane) const;
    /** Notes the presses and trades the session gave since the last frame. */
    void takeEvents(const ShopLookView& view);
    void control(ShopLookFrame& frame, const ShopLane& lane, const Rect& area,
                 ShopPointerAction action, usize row = 0) const;

    LegendsHudArt m_art;
    Font m_small;
    Font m_name;
    Font m_title;
    s32 m_nameRows = 0; ///< the rows of the small font's H
    std::array<Lane, 4> m_lanes;
};

} // namespace gdl::game
