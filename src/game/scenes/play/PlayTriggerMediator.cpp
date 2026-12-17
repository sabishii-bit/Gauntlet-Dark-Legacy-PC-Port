#include "game/scenes/play/PlayTriggerMediator.h"

#include "engine/core/Types.h"

#include "game/party/PlayerPowerups.h"

namespace gdl::game {
void PlayTriggerMediator::advanceTriggers(f32 seconds) {
    m_session.world()->updateTriggers(seconds, visitors(), false, occupiedFloors());
    m_combat.fixtures.syncFloors();
    m_combat.opponents.syncFloors();
    m_travel.transporters.syncFloors(m_session.world()->collision());
    handleTriggerEvents();
}

std::vector<TriggerVisitor> PlayTriggerMediator::visitors() const {
    std::vector<TriggerVisitor> out;
    for (usize i = 0; i < m_party.size(); ++i) {
        if (m_party.isDown(i) || m_party.simulation()[i].ghost) {
            continue;
        }
        const PlayerActor& actor = m_party.simulation()[i].actor;
        TriggerVisitor visitor;

        visitor.position = actor.stepAim();

        visitor.radius = actor.reach();
        visitor.height = actor.height();
        visitor.crystals = actor.save().progress().crystals;
        visitor.gargoylePieces = actor.save().progress().relics.gargoylePieces;
        visitor.sumner = actor.save().character == kSumnerClass;
        visitor.party = static_cast<s32>(i);

        if (m_party.simulation()[i].floor.object >= 0) {
            visitor.floorObject = m_party.simulation()[i].floor.object;
        } else if (const auto floor = m_session.world()->collision().floorAt(
                       visitor.position, 0.5f, 1.0f, 0.0f, WorldCollision::kPlayerSide,
                       WorldCollision::Prober::Player)) {
            visitor.floorObject = floor->object;
        }
        out.push_back(visitor);
    }
    return out;
}

std::vector<s32> PlayTriggerMediator::occupiedFloors() const {
    std::vector<s32> out;
    for (const auto& visitor : visitors()) {
        if (visitor.floorObject >= 0) {
            out.push_back(visitor.floorObject);
        }
    }
    const auto& enemies = m_combat.opponents.enemies();
    for (s32 enemy = 0; enemy < enemies.most(); ++enemy) {
        if (enemies.alive(enemy)) {
            const auto state = enemies.observe(enemy);
            if (state && !state->asleep) {
                if (const s32 floor = enemies.floorOf(enemy); floor >= 0) {
                    out.push_back(floor);
                } else if (const auto contact = m_session.world()->collision().floorAt(
                               enemies.positionOf(enemy), 0.1f, 0.1f)) {
                    out.push_back(contact->object);
                }
            }
        }
    }

    const auto& critters = m_combat.opponents.critters();
    for (s32 critter = 0; static_cast<usize>(critter) < critters.count(); ++critter) {
        if (!critters.alive(critter)) {
            continue;
        }
        if (const auto contact =
                m_session.world()->collision().floorAt(critters.positionOf(critter), 0.1f, 0.1f)) {
            out.push_back(contact->object);
        }
    }
    return out;
}

void PlayTriggerMediator::handleTriggerEvents() {
    m_triggerCues.handle(
        *m_session.world(), m_audio, m_session.services().sounds, m_session.switchCutscene(),
        {.help = [this](s32 id, usize index) { return m_hudLayer.postHelp(id, index); },
         .openMessage = [this](std::string_view name,
                               usize page) { return m_dialogue.openMessage(name, page); },
         .shake =
             [this] { m_session.shake().start(CameraShake::Target::Attention, 0, 180, 0.1f, 100); },
         .helpAt =
             [this](s32 id, const Vec3& position) {
                 return m_hudLayer.hud.postHelp(id, 0, m_party.simulation(), m_audio, -1, position);
             }});
}

void PlayTriggerMediator::updateSwitchCutscene(s32 ticks, f32 seconds) {
    m_session.world()->update(seconds, PlayerPowerups::timeStopped(m_party.simulation()));
    m_session.world()->updateTriggers(seconds, visitors(), true, occupiedFloors());

    m_cameras.watchOpponents();
    m_combat.fixtures.syncFloors();
    m_combat.opponents.syncFloors();
    const auto subjects = m_motion.stepParty(
        {}, true,
        m_cameras.movementYaws(m_cameras.bossCameraOn() ? m_session.bossCamera().yaw()
                                                        : m_cameras.sharedCamera().yaw()),
        ticks, seconds);
    m_session.shake().update(ticks);
    m_combat.attacks.updateProjectiles(seconds, m_party.simulation(), m_encounter.attackTargets());
    m_session.recordProjectiles(seconds);
    m_combat.attacks.updateStrikes(seconds, m_party.simulation(), m_encounter.attackTargets());
    m_session.dimmer().update(seconds);
    m_session.world()->setAmbientOffset(m_session.dimmer().offset());
    m_combat.effects.update(seconds);
    m_travel.portals.animate(seconds);
    m_travel.transporters.animate(seconds);
    handleTriggerEvents();
    m_session.switchCutscene().update(
        ticks, m_session.world()->triggers().settled(m_session.switchCutscene().target()));
    if (!m_session.switchCutscene().active()) {
        std::vector<CameraSubject> standing;
        for (usize i = 0; i < m_party.size(); ++i) {
            if (m_party.simulation()[i].life == PlayerLife::Standing) {
                standing.push_back(subjects[i]);
            }
        }
        m_cameras.snapAttention(standing);
        if (m_session.soloCameras()) {
            m_cameras.snapSeatCameras(subjects);
        }
    }
    m_output.updateAmbience();
}
}
