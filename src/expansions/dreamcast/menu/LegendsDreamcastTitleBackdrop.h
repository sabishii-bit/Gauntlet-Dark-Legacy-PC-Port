#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>

#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"

#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/menu/TitleBackdrop.h"

namespace gdl::game {

/**
 * The Dreamcast game's main menu background (state 0x800b, built by FUN_8c09c960): the static
 * set's eight OPTION_BACK tiles, carved stone filling the 512x384 screen, and in front of them the
 * Gauntlet Legends logo, GAUNTLET_LOGO_00 and _01 squeezed to 205 by 51 each (FUN_8c09c860).
 * Nothing in it moves or fades. The logo goes while the options page is open, as FUN_8c09c900
 * deletes it, and only it, when Options is chosen; it is back under the options scroll as that
 * burns away, since the menu screen the burn uncovers has it.
 */
class LegendsDreamcastTitleBackdrop final : public TitleBackdrop {
public:
    /** The static set, which the Dreamcast always holds loaded: both pictures are in it. */
    static constexpr std::string_view kStaticObjects = "static/objects.rom";
    static constexpr std::string_view kStaticTextures = "static/textures.rom";
    /** The files of the Dreamcast extraction the background cannot be drawn without. */
    static constexpr std::array<std::string_view, 2> kRequiredFiles{kStaticObjects,
                                                                    kStaticTextures};
    static constexpr Rect kScreen{0.0f, 0.0f, 512.0f, 384.0f};
    /** The logo's halves, created at (51, 294) and (256, 294) of the bottom-up screen, 205 by 51
     * (8c09c8d4, 8c09c8d8). */
    static constexpr std::array<Rect, 2> kLogoAreas{
        {{51.0f, 90.0f, 205.0f, 51.0f}, {256.0f, 90.0f, 205.0f, 51.0f}}};
    static constexpr std::array<std::string_view, 2> kLogoPictures{"GAUNTLET_LOGO_00",
                                                                   "GAUNTLET_LOGO_01"};

    /** The OPTION_BACK tiles of the static set's `pictures` joined into the one 512x384 picture
     * they make; throws FormatError naming a tile that is missing or not of its size. */
    static Image joinPicture(std::span<const formats::LegendsMapTexture> pictures);

    /** Takes the picture and the logo from the Dreamcast extraction's native folder `root` and
     * uploads them; false when the static set is not there. A set that cannot be read, or lacks
     * one of the pictures, throws, naming it, and uploads nothing. */
    bool load(RenderDevice& device, const std::filesystem::path& root);

    std::string_view id() const override { return kLegendsDreamcastHudStyle; }
    void draw(TitleBackdropFrame& frame, const TitleBackdropView& view) override;

private:
    std::unique_ptr<Texture> m_picture;
    std::array<std::unique_ptr<Texture>, 2> m_logo;
};

} // namespace gdl::game
