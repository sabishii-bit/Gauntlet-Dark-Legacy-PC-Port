#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl {
class Canvas;
class RenderDevice;
} // namespace gdl

namespace gdl::game {

/** What a backdrop needs to draw in depth before the title's 2D layers: the device and the frame
 * the title draws on. */
struct TitleBackdropScene {
    RenderDevice& device;
    const Mat4& frameProjection;
    f32 frameWidth;
    f32 frameHeight;
    const Mat4& screen; ///< the transform from the title's virtual screen (512x384) onto the frame
};

/** One frame's canvas, already begun on the title's virtual screen, and the device. */
struct TitleBackdropFrame {
    Canvas& canvas;
    RenderDevice& device;
};

/** What a backdrop reads of the title each frame. */
struct TitleBackdropView {
    s32 time = 0;      ///< the title's ticks since it opened
    s32 tickRate = 60; ///< those ticks a second, as the settings' timing gives them
    /** The logo glow's fade: in as the title opens, out idle or loading, and nought once loading
     * has faded it too far to draw. */
    u8 logoOpacity = 0;
    /** The options are open or their scroll burns away, and only then: Dark Legacy's glow is set
     * aside for both (attract.c 295-300). */
    bool logoHidden = false;
    /** The options page is open and not on its way out: false from the moment its scroll starts
     * to burn away, uncovering the menu it was opened over. */
    bool optionsOpen = false;
};

/** What the title screen and its menus are drawn on. It draws from the view alone and keeps no
 * clock, so a title drawn without a step, as under the netplay menus, shows it as it stood; it
 * takes its art as it opens. */
class TitleBackdrop {
public:
    virtual ~TitleBackdrop() = default;
    /** The backdrop's id, as the settings name it. */
    virtual std::string_view id() const = 0;
    /** Once a frame before its first draw: the texture uploads the frame needs. */
    virtual void prepare(RenderDevice& /*device*/) {}
    /** Draws what stands in depth behind the title's 2D layers, before its canvas begins; true
     * when that covered the whole frame, so the title lays no black under the canvas's draws. */
    virtual bool drawScene(const TitleBackdropScene& /*scene*/, const TitleBackdropView& /*view*/) {
        return false;
    }
    /** Draws the backdrop on the canvas, under the title's prompt, menus and scroll. */
    virtual void draw(TitleBackdropFrame& frame, const TitleBackdropView& view) = 0;
};

/** A main menu background an optional expansion offers. */
struct TitleBackdropOffer {
    std::string id;      ///< as the settings name it; never kDarkLegacyTitleBackdrop
    std::string label;   ///< the text id of its name
    bool usable = false; ///< whether this installation holds every file the backdrop needs

    bool operator==(const TitleBackdropOffer&) const = default;
};

/** The backdrops besides Dark Legacy's that the optional expansions offer the title. Nothing is
 * looked for until asked. */
class TitleBackdrops {
public:
    virtual ~TitleBackdrops() = default;
    /** The backdrops offered, usable on this installation or not, in the order the settings
     * list them; each ask looks on disk afresh. */
    virtual std::span<const TitleBackdropOffer> offers() = 0;
    /** Opens backdrop `id`, taking its art now; null, with one log line from the opener, when it
     * cannot. */
    virtual std::unique_ptr<TitleBackdrop> open(std::string_view id, RenderDevice& device) = 0;
};

} // namespace gdl::game
