#pragma once

#include <array>
#include <filesystem>
#include <string_view>

#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"

#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/scenes/LegendsN64MovieScene.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/menu/TitleBackdrop.h"

namespace gdl::game {

/**
 * The N64 game's main menu background (game state 8): the movie movies/title/justloop.wad that
 * e00734dc loads and e0074614 plays a frame a game frame, a live scene of a stone floor, the
 * GAUNTLET LEGENDS letters standing out of it and two torches whose flames cycle, seen by the
 * movie's camera. The N64 draws it into its 416x220 frame, which sits on the canvas where
 * LegendsN64Frame puts it, black beside and above it.
 *
 * The scene is drawn before the title's canvas and covers the frame, so the title lays no black
 * under it; the canvas then blacks everything outside the N64's picture. It is drawn unlit (see
 * LegendsN64MovieScene). Its logo stays when the options open: their scroll covers it.
 */
class LegendsN64TitleBackdrop final : public TitleBackdrop {
public:
    static constexpr std::string_view kModels = "movies/title/objects.wad";
    static constexpr std::string_view kSequences = "movies/title/seq.wad";
    /** The movie state 8 plays: TITLE2 and SHADOW on a loop, without the reveal. */
    static constexpr std::string_view kMovie = "movies/title/justloop.wad";
    /** game.bin's transform delta tables (file offsets 0x32b90 and 0x32f98) pose the trees. */
    static constexpr std::string_view kProgram = "_program/game.bin";
    /** The files of the N64 extraction the background cannot be drawn without. */
    static constexpr std::array<std::string_view, 4> kRequiredFiles{kModels, kSequences, kMovie,
                                                                    kProgram};
    /** The N64's frame on the canvas: its 416 columns across, and its 220 rows, the last of
     * which the video interface hides below the canvas's foot. */
    static constexpr f32 kFrameWidth = LegendsN64Frame::kWidth * LegendsN64Frame::kColumn;
    static constexpr f32 kFrameHeight = LegendsN64Frame::kHeight * LegendsN64Frame::kRow;
    static constexpr Rect kFrame{LegendsN64Frame::kLeft, LegendsN64Frame::kTop, kFrameWidth,
                                 kFrameHeight};
    /** The part of the canvas the N64's picture shows on: the frame's rows down to the last the
     * video interface shows (LegendsN64Frame::kRowsShown), at the canvas's foot. */
    static constexpr f32 kPictureHeight =
        static_cast<f32>(LegendsN64Frame::kRowsShown) * LegendsN64Frame::kRow;
    static constexpr Rect kPicture{LegendsN64Frame::kLeft, LegendsN64Frame::kTop, kFrameWidth,
                                   kPictureHeight};

    /** Takes the movie from the N64 extraction `root`; false when one of kRequiredFiles is not
     * there. A movie that cannot be read or drawn throws FormatError, saying why. */
    bool load(RenderDevice& device, const std::filesystem::path& root);

    /** Its 4:3 view, -1..1 across and up, onto the canvas's kFrame, wherever the canvas's
     * transform `screen` takes it. */
    static Mat4 toCanvas(const Mat4& screen);

    /** The scene it draws; for tests. */
    const LegendsN64MovieScene& scene() const { return m_scene; }

    std::string_view id() const override { return kLegendsN64HudStyle; }
    bool drawScene(const TitleBackdropScene& scene, const TitleBackdropView& view) override;
    void draw(TitleBackdropFrame& frame, const TitleBackdropView& view) override;

private:
    LegendsN64MovieScene m_scene;
};

} // namespace gdl::game
