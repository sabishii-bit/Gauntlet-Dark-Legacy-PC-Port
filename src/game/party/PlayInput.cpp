#include "game/party/PlayInput.h"

namespace gdl::game {

bool buttonsUp(const PlayInput& input) {
    const bool held = input.attack || input.usePotion || input.throwPotion || input.shieldPotion ||
                      input.strafe || input.strongAttack || input.turbo || input.combo;
    const bool pressed = input.defendPressed || input.chargePressed || input.attackPressed ||
                         input.turboAttackPressed || input.selector.up || input.selector.down ||
                         input.selector.left || input.selector.right || input.hintTopic != 0;
    const MenuInput& menu = input.menu;
    const bool asked = menu.select || menu.back || menu.start || menu.escape ||
                       menu.pointerPressed || menu.pointerBack;
    return !held && !pressed && !asked;
}

} // namespace gdl::game
