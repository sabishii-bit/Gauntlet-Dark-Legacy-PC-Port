#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/TextPainter.h"

#include "game/characters/Party.h"
#include "game/shop/ShopSession.h"
#include "game/shop/ShopSounds.h"
#include "game/shop/ShopStyleOffer.h"
#include "game/widgets/PointerTargets.h"

namespace gdl::game {

/** What a mouse control of the screen does. */
enum class ShopPointerAction : u8 { Buy, Sell, Previous, Next, Continue };

/** A mouse control in a lane: its seat's lane, the phase it is shown in, and for Buy and Sell
 * the catalog row. */
struct ShopPointerControl {
    s32 seat = 0;
    ShopPhase phase = ShopPhase::Done;
    ShopPointerAction action = ShopPointerAction::Continue;
    usize row = 0;

    bool operator==(const ShopPointerControl&) const = default;
};

/** What Dark Legacy's own screen lends another look: its pictures by name, its lettering and
 * its words. A look borrows what its own game has no picture for. */
class DarkLegacyShopArt {
public:
    /** The picture `name` of Dark Legacy's shop, inventory or static sets; null without one. */
    virtual const Texture* art(std::string_view name) = 0;
    /** Dark Legacy's menu lettering. */
    virtual const TextPainter& lettering() const = 0;
    /** The game's text `id`, in the language chosen. */
    virtual std::string_view words(std::string_view id) const = 0;

protected:
    ~DarkLegacyShopArt() = default;
};

/** One frame's canvas, already begun on the screen's 512x384, and what a look draws with. */
struct ShopLookFrame {
    Canvas& canvas;
    RenderDevice& device;
    DarkLegacyShopArt& darkLegacy;
    /** Where the look lays out what the mouse can press, each with the part of the screen its
     * lane answers in. */
    PointerTargets<ShopPointerControl>& controls;
};

/** What a look reads of the screen each frame. The session is the game's own: a look changes
 * how the results and the shop are seen, never what is tallied, bought or sold. Of this peer's
 * own presses it says only what ShopLook::tradesSideways and ShopLook::rowsMoving say. */
struct ShopLookView {
    const ShopSession& session;
    /** What each seat's pointer rests on, if anything. */
    std::span<const std::optional<ShopPointerControl>, 4> hovered;
    f64 seconds = 0; ///< how long the screen has been open, by the time its updates were given
    bool bossLevel = false; ///< the level the results are for was a boss's
    /** The cues the session gave since the look last drew, oldest first: what was pressed and
     * traded, for a look that lights its controls by them. */
    std::span<const ShopEvent> events;
};

/** A look of the results and shop screen. It takes all its art as it is opened and draws the
 * whole screen each frame; one that throws is let go and Dark Legacy's own look draws on. */
class ShopLook {
public:
    virtual ~ShopLook() = default;
    virtual std::string_view id() const = 0;
    /** The part of the 512x384 screen in which seat `seat`'s lane answers the mouse. */
    virtual Rect laneArea(s32 seat) const = 0;
    virtual void draw(ShopLookFrame& frame, const ShopLookView& view) = 0;
    /** Whether, as in this look's own game, right buys one of the row shown and left sells one,
     * a press at a time and the row kept, where Dark Legacy's left and right move the cursor:
     * the menus' right and left and the player's own walking right and left. Read for this
     * peer's own presses alone: what reaches the others is the trade. */
    virtual bool tradesSideways() const noexcept { return false; }
    /** Whether seat `seat`'s rows are still moving to their places, as this look last drew
     * them: a trade this peer presses for the seat meanwhile is dropped, as the look's own game
     * ignores a seat's presses while its list moves. */
    virtual bool rowsMoving(s32 /*seat*/) const noexcept { return false; }
    /** A new visit of a screen kept open (the online Tower's shop): what the look keeps of the
     * last visit starts over. */
    virtual void beginVisit() {}
};

/** The looks besides Dark Legacy's that the optional expansions offer for the results and
 * shop. Nothing is looked for until asked. */
class ShopStyles {
public:
    virtual ~ShopStyles() = default;
    /** The looks offered, usable on this installation or not, in the order the settings list
     * them; each ask looks on disk afresh. */
    virtual std::span<const ShopStyleOffer> offers() = 0;
    /** Opens look `id` for `party`, taking its art now; null, with one log line from the
     * opener, when it cannot. */
    virtual std::unique_ptr<ShopLook> open(std::string_view id, RenderDevice& device,
                                           DarkLegacyShopArt& darkLegacy,
                                           std::span<const PartyMember> party) = 0;
    /** Opens what look `id`'s own game is heard saying on the screen; null, Dark Legacy's
     * sounds heard, when it has nothing of its own or it cannot be opened. */
    virtual std::unique_ptr<ShopSounds> openSounds(std::string_view /*id*/,
                                                   const ShopSoundsSetup& /*setup*/) {
        return nullptr;
    }
};

} // namespace gdl::game
