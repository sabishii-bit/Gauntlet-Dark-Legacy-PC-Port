#include "game/characters/Progression.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/PowerupFlags.h"
#include "game/enemies/DeathRules.h"
#include "game/enemies/LevelOpponents.h"
#include "game/party/PlayerHealth.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/PowerupEffects.h"

namespace gdl::game {
std::vector<EnemyView> LevelOpponents::enemyViews(std::span<const PlayerRuntime> players) {
    std::vector<EnemyView> views;
    views.reserve(players.size());
    for (const PlayerRuntime& player : players) {
        const PlayerActor& actor = player.actor;
        EnemyView view;
        view.player = actor.player();
        view.position = actor.position();
        view.decoy = player.mikey.target();
        view.radius = actor.radius();
        view.collisionRadius = actor.reach();
        view.height = actor.height();
        view.collisionHeight = actor.followPoint().y - actor.position().y;
        view.level = experienceLevel(actor.save().experience());
        view.hidden = player.life != PlayerLife::Standing;
        view.arriving = player.arrival.active();
        view.damageable = PlayerHealth::canBeDamaged(player);
        view.recentlyHit = player.effectGap > 0 || player.breathGap > 0;
        view.blockableAttack = player.figure != nullptr && PlayerAnimator::isBlockableAttack(
                                                               player.figure->animator().action());
        const auto powerups = player.arrival.active()
                                  ? PowerupEffects{}
                                  : PowerupEffects::of(actor.save().progress().inventory);
        view.invisible = player.arrival.active() || powerups.invisible();
        view.antiDeath = (powerups.armor & DeathRules::kProtection) != 0;
        view.heldDeath = player.deathHeld;
        view.reflects = (powerups.armor & armor::kReflects) != 0;
        if ((powerups.special & powerup::kHealthVamp) != 0) {
            view.meleeWard = EnemyMeleeWard::HealthVamp;
        } else if ((powerups.special & powerup::kHandOfDeath) != 0) {
            view.meleeWard = EnemyMeleeWard::HandOfDeath;
        }
        view.captured = player.capture.held();
        view.comboRiding = player.combo.riding;
        view.it = player.itTicks > 0;
        views.push_back(view);
    }
    return views;
}

std::vector<EnemyView> LevelOpponents::views(std::span<const PlayerRuntime> players) const {
    std::vector<EnemyView> views = enemyViews(players);
    for (EnemyView& view : views) {
        view.invisible = view.invisible || unseen(view.player);
    }
    return views;
}

void LevelOpponents::setUnseen(s32 player, bool unseen) {
    if (player >= 0 && static_cast<usize>(player) < m_sim.unseen.size()) {
        m_sim.unseen[static_cast<usize>(player)] = unseen;
    }
}
}
