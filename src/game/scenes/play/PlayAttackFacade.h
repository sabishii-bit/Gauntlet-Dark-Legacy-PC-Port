#pragma once
#include <functional>
#include <optional>
#include <span>
#include <string_view>

#include "engine/core/Types.h"

#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PlayerRuntime.h"

namespace gdl::game {
class PlayAttackFacade {
public:
    PlayAttackFacade(std::span<PlayerRuntime> players, PlayerAttacks& attacks,
                     PlayerArsenal& arsenal, const PlayerAttacks::Targets& targets)
        : m_players(players), m_attacks(attacks), m_arsenal(arsenal), m_targets(targets) {}
    void ramBarrels(usize index) { m_attacks.ramBarrels(index, m_players, m_targets); }
    void melee(usize index) { m_attacks.melee(index, m_players, m_targets); }
    void comboStart(usize index) { m_attacks.comboStart(index, m_players); }
    void useItemAttack(usize index) { m_attacks.useItemAttack(index, m_players); }
    void shieldPotion(usize index) { m_attacks.shieldPotion(index, m_players); }
    void usePotion(usize index) { m_attacks.usePotion(index, m_players); }
    void showBlock(usize index, f32 taken, f32 left) {
        m_attacks.showBlock(index, taken, left, m_players);
    }
    void cry(usize index, std::string_view voice) { m_attacks.cry(index, voice, m_players); }
    std::optional<Vec3> grabDeath(usize index, s32 ticks, bool allowed, f32 startYaw) {
        return m_attacks.grabDeath(index, ticks, allowed, startYaw, m_players, m_targets);
    }
    ComboImpact comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from, const Vec3& to,
                            bool autoAttack) {
        return m_attacks.comboImpact(flier, thrower, blow, from, to, autoAttack, m_players,
                                     m_targets);
    }
    void updateProjectiles(f32 seconds) {
        m_attacks.updateProjectiles(seconds, m_players, m_targets);
    }
    void updateStrikes(f32 seconds) { m_attacks.updateStrikes(seconds, m_players, m_targets); }
    void updateShields(f32 seconds) { m_attacks.updateShields(seconds, m_players, m_targets); }
    void strikeFrameTargets(f32 seconds) {
        m_attacks.strikeFrameTargets(seconds, m_players, m_targets);
    }

    void advanceTurbo(usize index, s32 ticks, f32 seconds,
                      const std::function<void(s32, usize)>& help) {
        m_attacks.updateTurbo(index, ticks, seconds, m_players, help);
    }
    void launchSuperShot(usize index, std::optional<Vec3> target) {
        auto& player = m_players[index];
        m_arsenal.launchSuperShot(player.actor, player.figure.get(), target);
    }
    void throwPotion(usize index) {
        auto& member = m_players[index];
        m_arsenal.throwPotion(member.actor,
                              member.figure ? member.figure->animator().potionThrowTicks() : 0,
                              member.figure ? member.figure->animator().player().generation() : 0);
    }
    void launchWeapon(usize index, const Vec3& direction, f32 scale, bool spreads,
                      std::optional<Vec3> target) {
        const auto& member = m_players[index];
        m_arsenal.launchWeapon(member.actor, member.figure.get(), direction, scale, spreads, target,
                               std::nullopt, member.cursorAiming);
    }
    void launchFamiliar(usize index, std::optional<Vec3> target) {
        const auto& member = m_players[index];
        m_arsenal.launchFamiliar(member.actor, member.figure.get(), target, member.cursorAiming);
    }
    std::optional<Vec3> aim(usize index, const Vec3& direction) {
        return m_attacks.aim(m_players[index].actor, direction, m_targets,
                             m_players[index].cursorAiming);
    }
    PlayerDeed attackDeed(usize index, bool strong, bool moved, s32 chain, const Vec3& facing) {
        return m_attacks.attackDeed(m_players[index].actor, strong, m_targets, moved, chain,
                                    facing);
    }
    PlayerDeed automaticMeleeDeed(usize index, const Vec3& facing) {
        return m_attacks.automaticMeleeDeed(m_players[index].actor, m_targets, facing);
    }
    std::optional<MeleeSense> meleeSense(usize index, bool held, const Vec3& facing) {
        return m_attacks.meleeSense(m_players[index].actor, held, m_targets, facing);
    }
    std::optional<Vec3> deathContact(usize index, f32 startYaw) {
        return m_attacks.deathContact(index, startYaw, m_players, m_targets);
    }

private:
    std::span<PlayerRuntime> m_players;
    PlayerAttacks& m_attacks;
    PlayerArsenal& m_arsenal;
    PlayerAttacks::Targets m_targets;
};
}
