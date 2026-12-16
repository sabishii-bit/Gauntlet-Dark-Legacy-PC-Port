#pragma once

#include <optional>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/players/PlayerControls.h"
#include "game/widgets/MenuInput.h"

namespace gdl::game {

/** A seat's one-shot trade with the tower's shop: a row bought or sold, or the visit left. The
 * kinds' numbers travel on the wire; append only with a protocol version change. */
struct ShopOrder {
    enum class Kind : u8 { None, Buy, Sell, Leave };
    Kind kind = Kind::None;
    u8 row = 0; ///< the catalog row a Buy or Sell names; zero otherwise
    bool operator==(const ShopOrder&) const = default;
};

/** One player's input for a simulation update. Local UI fields are never serialized. */
struct PlayInput {
    MoveInput move;
    Vec3 consoleFlight{0}; ///< world-space noclip wish; ignored unless the seat's noclip is on
    std::optional<Vec3>
        aimDirection; ///< horizontal world facing; zero retains yaw, absent for a stick
    MenuInput menu;
    bool movieSkipPressed = false; ///< assigned-device online vote; never a gameplay datagram
    bool attack = false;           ///< the attack button is held
    bool usePotion = false;
    bool throwPotion = false;
    bool shieldPotion = false; ///< the shield potion button is held
    bool strafe = false;       ///< the strafe button is held
    bool freeMove = false;     ///< Robotron: the keys walk the camera's way; the mouse aims attacks
    bool strongAttack = false; ///< the slow attack button is held
    bool turbo = false;        ///< the turbo button is held
    bool defendPressed = false;      ///< one guard gesture per turbo/defend press
    bool combo = false;              ///< the combo button is held: a partner ahead is taken hold of
    bool chargePressed = false;      ///< the charge button went down this frame
    bool attackPressed = false;      ///< the attack button went down this frame
    bool turboAttackPressed = false; ///< resolved same-device chord, not two merged buttons
    SelectorInput selector;          ///< this frame's presses for the powerup selector
    u8 hintTopic = 0;                ///< captured Sumner row + 1; never a pointer coordinate
    u8 hintRevision = 0;             ///< menu revision observed when the row was clicked
    ShopOrder shopOrder;             ///< one-shot; never predicted or repeated
};

/** Whether every button `input` reads is up: nothing held, pressed or asked of a menu. Movement,
 * aim and the keyboard's walking scheme are not buttons. */
bool buttonsUp(const PlayInput& input);

} // namespace gdl::game
