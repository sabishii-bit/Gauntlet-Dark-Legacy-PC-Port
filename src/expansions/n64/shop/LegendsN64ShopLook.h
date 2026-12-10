#pragma once

#include <array>
#include <filesystem>
#include <memory>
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
 * The N64 game's tally and shop panels (Transitions.bin's screens 0x28 and 0x15), as a look of
 * Dark Legacy's results and shop. Each seat has a panel 104 by 170 of the N64's 416x220 frame,
 * a piece of the night picture of the tower inside a border that pulses. The tally is "You /
 * Live!" over a line that counts, with the gold, skull and weapon heaps rising from the
 * panel's foot and their figures under it; the shop is a parchment that shows one item at a
 * time between its Sell and Buy arrows.
 *
 * What is tallied, sold and pressed stays Dark Legacy's. The N64 reaches its shop from
 * Sumner and buys with right and sells with left: here its parchment shows the row Dark
 * Legacy's cursor is on, and the prompts for the N64's own controls are left off. It has no
 * stats or inventory page: Dark Legacy's are lettered on the parchment and the panel.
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

    bool load(RenderDevice& device, const std::filesystem::path& root,
              DarkLegacyShopArt& darkLegacy, std::span<const PartyMember> party);

    std::string_view id() const override;
    Rect laneArea(s32 seat) const override;
    void draw(ShopLookFrame& frame, const ShopLookView& view) override;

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

private:
    struct Font {
        BitmapFont glyphs;
        std::unique_ptr<Texture> sheet;
        TextPainter text;
    };
    /** What a seat's shop remembers between frames. */
    struct Lane {
        s32 cursor = -1;            ///< the row it last showed; -1 before any
        s32 moved = 0;              ///< which arrow its last move lit: -1 up, 1 down
        std::optional<f64> movedAt; ///< when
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
    void control(ShopLookFrame& frame, const ShopLane& lane, const Rect& area,
                 ShopPointerAction action, usize row = 0) const;

    LegendsHudArt m_art;
    Font m_small;
    Font m_name;
    Font m_title;
    std::array<Lane, 4> m_lanes;
};

} // namespace gdl::game
